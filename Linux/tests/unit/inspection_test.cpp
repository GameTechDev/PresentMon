// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Inspection/InspectionChannelHandler.h>
#include <Inspection/SurfaceImage.h>

#include <InjectedFramework/Inspection.h>

#include <Ipc/ClientRuntime.h>
#include <Ipc/RecorderReactor.h>

#include "unit_test_helpers.h"
#include <Ipc/Inspection.h>
#include <Ipc/PacketCodec.h>

#include "DeferredChecks.h"

#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace ipc = pmon::lin::ipc;
namespace insp = pmon::lin::insp;
namespace ifr = pmon::lin::ifr;
namespace fs = std::filesystem;
namespace chro = std::chrono;
using pmon::lin::test::DeferredChecks;

namespace {
using unit_test::WaitFor;

/// Bytes of `values`.
std::vector<std::byte> Bytes_(const std::vector<int>& values)
{
	std::vector<std::byte> bytes;
	for (const int value : values) {
		bytes.push_back((std::byte)value);
	}
	return bytes;
}

/// Little-endian bytes of one packed 32-bit texel.
std::vector<std::byte> Texel_(const uint32_t packed)
{
	std::vector<std::byte> bytes(4);
	std::memcpy(bytes.data(), &packed, sizeof(packed));
	return bytes;
}

/// Memfd holding `contents`; seals it against shrinking when `seal`.
ipc::OwnedFd Memfd_(const std::vector<std::byte>& contents, const bool seal)
{
	ipc::OwnedFd fd(memfd_create("pmon-inspection-test", MFD_CLOEXEC | MFD_ALLOW_SEALING));
	REQUIRE(fd.Get() >= 0);
	REQUIRE(write(fd.Get(), contents.data(), contents.size()) == (ssize_t)contents.size());
	if (seal) {
		REQUIRE(fcntl(fd.Get(), F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE) == 0);
	}
	return fd;
}

/// Fresh temporary directory, removed with the object.
struct TempDir
{
	explicit TempDir(const std::string& name)
		: path(fs::temp_directory_path() / std::format("pmon-inspection-test-{}-{}", name, getpid()))
	{
		fs::remove_all(path);
		fs::create_directories(path);
	}
	~TempDir() { fs::remove_all(path); }
	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;

	fs::path path;
};

/// Started reactor with an inspection handler.
struct InspectionRecorder
{
	InspectionRecorder()
	{
		reactor.AddHandler(inspection);
		reactor.Start();
	}
	~InspectionRecorder() { reactor.Stop(); }
	InspectionRecorder(const InspectionRecorder&) = delete;
	InspectionRecorder& operator=(const InspectionRecorder&) = delete;

	ipc::RecorderReactor reactor;
	insp::InspectionChannelHandler inspection{reactor};
};

using unit_test::ClientConfigFor;

/// Plays the injected framework's present loop on surface 9 until `armedAt` reports a request, then lets `answer`
/// reply. The loop and its answer run on a worker thread, so they record expectations in `deferred_`; the destructor
/// joins the thread and replays them on the test thread.
class PresentLoop
{
public:
	/// Answers one armed request. Expectations go through the DeferredChecks argument, never CHECK, because this runs
	/// off the test thread.
	using Answer = std::function<void(const ifr::ArmedInspection&, DeferredChecks&)>;
	/// `firstSerial` must exceed every serial an earlier loop on the same port used: present serials only increase in
	/// the product, and a repeated serial would match the port's previously armed (stale) request.
	PresentLoop(ifr::InspectionPort& port, Answer answer, const uint64_t firstSerial = 1)
		: thread_([&port, answer = std::move(answer), firstSerial, this] {
			uint64_t serial = firstSerial - 1;
			while (!stop_.load()) {
				++serial;
				port.OnPresentStarting(ifr::PresentStarting{.surface = 9, .serial = serial, .startNs = 1000});
				if (const std::optional<ifr::ArmedInspection> armed = port.ArmedAt(9, serial)) {
					PMON_DEFERRED_CHECK(deferred_, !port.ArmedAt(9, serial + 1));
					PMON_DEFERRED_CHECK(deferred_, !port.ArmedAt(8, serial));
					answer(*armed, deferred_);
					return;
				}
				std::this_thread::sleep_for(chro::milliseconds(2));
			}
		})
	{}
	~PresentLoop()
	{
		stop_.store(true);
		thread_.join();
		deferred_.Replay();
	}
	PresentLoop(const PresentLoop&) = delete;
	PresentLoop& operator=(const PresentLoop&) = delete;
private:
	std::atomic<bool> stop_{false};
	/// Expectations recorded by the answer and the loop; declared before thread_ so it exists when the thread starts.
	DeferredChecks deferred_;
	std::thread thread_;
};
} // namespace

TEST_CASE("Captured texels convert to RGBA8 for every pixel layout", "[unit][ci][inspection]")
{
	// Two texels per row, row pitch padded to 12 bytes.
	std::vector<std::byte> bgra = Bytes_({1, 2, 3, 4, 5, 6, 7, 8, 0xEE, 0xEE, 0xEE, 0xEE});
	const insp::RgbaImage fromBgra = insp::ConvertToRgba8(bgra, ipc::PixelLayout::Bgra8, 2, 1, 12, false);
	CHECK(fromBgra.width == 2);
	CHECK(fromBgra.height == 1);
	CHECK(fromBgra.pixels == Bytes_({3, 2, 1, 4, 7, 6, 5, 8}));
	CHECK(insp::ConvertToRgba8(bgra, ipc::PixelLayout::Rgba8, 2, 1, 12, false).pixels ==
		  Bytes_({1, 2, 3, 4, 5, 6, 7, 8}));
	CHECK(insp::ConvertToRgba8(bgra, ipc::PixelLayout::Bgra8, 2, 1, 12, true).pixels ==
		  Bytes_({3, 2, 1, 255, 7, 6, 5, 255}));

	// 10-bit channels round to 8 bits; 2-bit alpha spreads over 0..255.
	const uint32_t packed = 1023u | (0u << 10) | (512u << 20) | (2u << 30);
	CHECK(insp::ConvertToRgba8(Texel_(packed), ipc::PixelLayout::Rgb10A2, 1, 1, 4, false).pixels ==
		  Bytes_({255, 0, 128, 170}));
	CHECK(insp::ConvertToRgba8(Texel_(packed), ipc::PixelLayout::Bgr10A2, 1, 1, 4, false).pixels ==
		  Bytes_({128, 0, 255, 170}));
	CHECK(insp::ConvertToRgba8(Texel_(packed | (3u << 30)), ipc::PixelLayout::Rgb10A2, 1, 1, 4, false).pixels[3] ==
		  (std::byte)255);

	CHECK_THROWS_AS(insp::ConvertToRgba8(bgra, ipc::PixelLayout::Bgra8, 2, 2, 12, false), std::invalid_argument);
	CHECK_THROWS_AS(insp::ConvertToRgba8(bgra, ipc::PixelLayout::Bgra8, 4, 1, 12, false), std::invalid_argument);
	CHECK_THROWS_AS(insp::ConvertToRgba8(bgra, (ipc::PixelLayout)99, 2, 1, 12, false), std::invalid_argument);
}

TEST_CASE("Surface PNGs are written privately with a PNG signature", "[unit][ci][inspection]")
{
	const TempDir dir("png");
	const fs::path path = dir.path / "overlay.png";
	insp::WritePng(insp::RgbaImage{.width = 2, .height = 2, .pixels = std::vector<std::byte>(16, (std::byte)0x7F)},
				   path);
	std::ifstream file(path, std::ios::binary);
	std::array<char, 8> signature{};
	file.read(signature.data(), signature.size());
	CHECK(std::memcmp(signature.data(), "\x89PNG\r\n\x1a\n", 8) == 0);
	struct stat info{};
	REQUIRE(stat(path.c_str(), &info) == 0);
	CHECK((info.st_mode & 0777) == 0600);
	CHECK_THROWS(insp::WritePng(insp::RgbaImage{.width = 1, .height = 1, .pixels = Bytes_({0, 0, 0, 0})},
								dir.path / "missing" / "x.png"));
}

TEST_CASE("Surface memfds are read only when shrink-sealed and large enough", "[unit][ci][inspection]")
{
	const std::vector<std::byte> contents = Bytes_({1, 2, 3, 4, 5, 6, 7, 8});
	CHECK_THROWS_AS(insp::ReadSealedMemfd(Memfd_(contents, false).Get(), 8), std::runtime_error);
	const ipc::OwnedFd sealed = Memfd_(contents, true);
	CHECK_THROWS_AS(insp::ReadSealedMemfd(sealed.Get(), 9), std::runtime_error);
	CHECK(insp::ReadSealedMemfd(sealed.Get(), 8) == contents);
	CHECK(insp::ReadSealedMemfd(sealed.Get(), 4) == Bytes_({1, 2, 3, 4}));
	CHECK(insp::ReadSealedMemfd(sealed.Get(), 0).empty());
}

TEST_CASE("Inspection records round-trip through the packet codec", "[unit][ci][inspection][ipc]")
{
	const ipc::InspectSurface surface{.requestId = 3,
									  .section = ipc::InspectSection::SurfaceOverlay,
									  .surface = 9,
									  .serial = 41,
									  .width = 640,
									  .height = 480,
									  .rowPitch = 2560,
									  .layout = ipc::PixelLayout::Bgr10A2,
									  .augmented = 1,
									  .bytes = 2560u * 480u};
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		ipc::PacketHeader{.channel = ipc::ChannelKind::Inspection, .messageType = ipc::kInspectSurface}, surface);
	CHECK(bytes.size() <= ipc::MaxDatagramBytes(ipc::ChannelKind::Inspection));
	ipc::PacketReader reader(bytes);
	CHECK(reader.Read<ipc::PacketHeader>().messageType == ipc::kInspectSurface);
	const ipc::InspectSurface decoded = reader.Read<ipc::InspectSurface>();
	reader.ExpectEnd();
	CHECK(decoded.section == ipc::InspectSection::SurfaceOverlay);
	CHECK(decoded.layout == ipc::PixelLayout::Bgr10A2);
	CHECK(decoded.serial == 41);
	CHECK(decoded.bytes == 2560u * 480u);
	CHECK(decoded.augmented == 1);

	const ipc::InspectPart part{.requestId = 3,
								.section = ipc::InspectSection::UiTree,
								.status = ipc::InspectStatus::Unavailable,
								.surface = 9,
								.serial = 41,
								.generation = 7,
								.body = ipc::LongText{std::string("overlay hidden")}};
	const std::vector<std::byte> partBytes = ipc::EncodePacketToVector(
		ipc::PacketHeader{.channel = ipc::ChannelKind::Inspection, .messageType = ipc::kInspectPart}, part);
	ipc::PacketReader partReader(partBytes);
	(void)partReader.Read<ipc::PacketHeader>();
	const ipc::InspectPart decodedPart = partReader.Read<ipc::InspectPart>();
	CHECK(decodedPart.status == ipc::InspectStatus::Unavailable);
	CHECK(decodedPart.generation == 7);
	CHECK(decodedPart.body.value == "overlay hidden");

	CHECK(std::string(ipc::InspectSectionToken(ipc::InspectSection::SurfaceComposed)) == "composed");
	CHECK(std::string(ipc::InspectSectionToken((ipc::InspectSection)0x40)) == "unknown");
}

TEST_CASE("A disabled inspection port never arms or sends", "[unit][ci][inspection]")
{
	ipc::ClientRuntime unconfigured(ipc::ClientConfig{});
	ifr::InspectionPort port(unconfigured, true);
	CHECK_FALSE(port.Enabled());
	port.OnPresentStarting(ifr::PresentStarting{.surface = 1, .serial = 1});
	CHECK_FALSE(port.ArmedAt(1, 1));
	CHECK(port.SendSurface(ipc::InspectSurface{}, -1) == ipc::EmitResult::Unavailable);

	InspectionRecorder recorder;
	ipc::ClientRuntime runtime(ClientConfigFor(recorder.reactor.SocketSpec()));
	ifr::InspectionPort off(runtime, false);
	CHECK_FALSE(off.Enabled());
	off.OnPresentStarting(ifr::PresentStarting{.surface = 1, .serial = 1});
	std::this_thread::sleep_for(chro::milliseconds(50));
	CHECK(recorder.inspection.GetConnectedPids().empty());
}

TEST_CASE("Inspection answers one armed present with text parts and sealed surface pixels",
		  "[unit][ci][inspection][ipc]")
{
	InspectionRecorder recorder;
	ipc::ClientRuntime runtime(ClientConfigFor(recorder.reactor.SocketSpec()));
	ifr::InspectionPort port(runtime, true);
	REQUIRE(port.Enabled());
	const uint32_t pid = (uint32_t)getpid();
	port.OnPresentStarting(ifr::PresentStarting{.surface = 9, .serial = 0});
	REQUIRE(WaitFor([&] { return recorder.inspection.GetConnectedPids() == std::vector<uint32_t>{pid}; }));
	const TempDir dir("flow");

	SECTION("every requested section arrives")
	{
		const uint32_t sections = (uint32_t)ipc::InspectSection::Metrics |
								  (uint32_t)ipc::InspectSection::SurfaceOverlay |
								  (uint32_t)ipc::InspectSection::SurfaceComposed;
		// Memfd_ asserts with REQUIRE, which is only valid on the test thread, so build it before the worker starts.
		const ipc::OwnedFd overlayFd = Memfd_(Bytes_({0, 0, 0xFF, 0x80, 0, 0, 0, 0}), true);
		std::future<insp::InspectionResult> result = std::async(std::launch::async, [&] {
			return recorder.inspection.Inspect(pid, sections, dir.path, chro::milliseconds(3000));
		});
		const PresentLoop loop(port, [&](const ifr::ArmedInspection& armed, DeferredChecks& deferred) {
			PMON_DEFERRED_CHECK(deferred, armed.sections == sections);
			PMON_DEFERRED_CHECK(deferred, armed.Wants(ipc::InspectSection::SurfaceOverlay));
			PMON_DEFERRED_CHECK(deferred, !armed.Wants(ipc::InspectSection::UiTree));
			// An unrequested UI tree still names the generation the surfaces show.
			port.SendPart(armed, ipc::InspectSection::UiTree, ipc::InspectStatus::Ok, 5, R"({"nodes":[]})");
			port.SendPart(armed, ipc::InspectSection::Metrics, ipc::InspectStatus::Ok, 5, R"({"buffers":[]})");
			PMON_DEFERRED_CHECK(deferred,
								port.SendSurface(ipc::InspectSurface{.requestId = armed.requestId,
																	 .section = ipc::InspectSection::SurfaceOverlay,
																	 .surface = armed.surface,
																	 .serial = armed.serial,
																	 .width = 2,
																	 .height = 1,
																	 .rowPitch = 8,
																	 .layout = ipc::PixelLayout::Bgra8,
																	 .augmented = 1,
																	 .bytes = 8},
												 overlayFd.Get()) == ipc::EmitResult::Sent);
			port.SendPart(armed, ipc::InspectSection::SurfaceComposed, ipc::InspectStatus::Unavailable, 0,
						  "swapchain lacks TRANSFER_SRC");
		});
		const insp::InspectionResult inspected = result.get();
		CHECK(inspected.postedTo == 1);
		REQUIRE(inspected.armed);
		CHECK(inspected.surface == 9);
		CHECK(inspected.serial > 0);
		CHECK(inspected.armedNs == 1000);
		CHECK(inspected.generation == 5);
		REQUIRE(inspected.sections.size() == 3);
		CHECK(inspected.sections[0].section == ipc::InspectSection::Metrics);
		CHECK(inspected.sections[0].ok);
		CHECK(inspected.sections[0].body == R"({"buffers":[]})");
		const insp::SectionResult& overlay = inspected.sections[1];
		CHECK(overlay.ok);
		CHECK(overlay.file == dir.path / "overlay.png");
		CHECK(fs::exists(overlay.file));
		CHECK(overlay.width == 2);
		CHECK(overlay.generation == 5);
		CHECK(overlay.augmented);
		CHECK_FALSE(inspected.sections[2].ok);
		CHECK(inspected.sections[2].reason == "swapchain lacks TRANSFER_SRC");
		const insp::InspectionChannelStats stats = recorder.inspection.Stats();
		CHECK(stats.requests == 1);
		CHECK(stats.armed == 1);
		CHECK(stats.surfaces == 1);
	}
	SECTION("unanswered sections time out with a reason")
	{
		std::future<insp::InspectionResult> result = std::async(std::launch::async, [&] {
			return recorder.inspection.Inspect(pid, (uint32_t)ipc::InspectSection::UiTree, dir.path,
											   chro::milliseconds(1500));
		});
		const PresentLoop loop(port, [](const ifr::ArmedInspection&, DeferredChecks&) {});
		const insp::InspectionResult inspected = result.get();
		CHECK(inspected.armed);
		REQUIRE(inspected.sections.size() == 1);
		CHECK_FALSE(inspected.sections[0].ok);
		CHECK(inspected.sections[0].reason == "no answer before the timeout");
		CHECK_FALSE(inspected.generation);
	}
	SECTION("a second request arms after the first was claimed (sequence ids stay monotonic)")
	{
		const auto runOne = [&](const uint64_t firstSerial) {
			std::future<insp::InspectionResult> result = std::async(std::launch::async, [&] {
				return recorder.inspection.Inspect(pid, (uint32_t)ipc::InspectSection::Metrics, dir.path,
												   chro::milliseconds(3000));
			});
			const PresentLoop loop(
				port,
				[&](const ifr::ArmedInspection& armed, DeferredChecks& deferred) {
					port.SendPart(armed, ipc::InspectSection::Metrics, ipc::InspectStatus::Ok, 1, R"({"ok":true})");
				},
				firstSerial);
			return result.get();
		};
		const insp::InspectionResult first = runOne(1);
		REQUIRE(first.armed);
		REQUIRE(first.sections.size() == 1);
		CHECK(first.sections[0].ok);
		// Present serials only increase, so the second loop continues after the serial the first request armed at.
		const insp::InspectionResult second = runOne(first.serial + 1);
		REQUIRE(second.armed);
		REQUIRE(second.sections.size() == 1);
		CHECK(second.sections[0].ok);
		CHECK(recorder.inspection.Stats().requests == 2);
		CHECK(recorder.inspection.Stats().armed == 2);
	}
	SECTION("a section over the text limit arrives as unavailable with its size, never cut")
	{
		std::future<insp::InspectionResult> result = std::async(std::launch::async, [&] {
			return recorder.inspection.Inspect(pid, (uint32_t)ipc::InspectSection::Metrics, dir.path,
											   chro::milliseconds(3000));
		});
		const PresentLoop loop(port, [&](const ifr::ArmedInspection& armed, DeferredChecks& deferred) {
			port.SendPart(armed, ipc::InspectSection::Metrics, ipc::InspectStatus::Ok, 0,
						  std::string(ipc::kLongTextMaxBytes + 1, 'x'));
		});
		const insp::InspectionResult inspected = result.get();
		REQUIRE(inspected.sections.size() == 1);
		CHECK_FALSE(inspected.sections[0].ok);
		CHECK(inspected.sections[0].reason ==
			  std::format("metrics section is {} bytes; limit {}", ipc::kLongTextMaxBytes + 1, ipc::kLongTextMaxBytes));
	}
	SECTION("hostile records are bounded, deduplicated, and never taken for pixels")
	{
		const uint32_t sections = (uint32_t)ipc::InspectSection::Metrics |
								  (uint32_t)ipc::InspectSection::SurfaceSwapchain |
								  (uint32_t)ipc::InspectSection::SurfaceComposed;
		// Built on the test thread: Memfd_ asserts with REQUIRE, which is not valid on the worker.
		const ipc::OwnedFd pixels = Memfd_(Bytes_({0, 0, 0, 0}), true);
		std::future<insp::InspectionResult> result = std::async(std::launch::async, [&] {
			return recorder.inspection.Inspect(pid, sections, dir.path, chro::milliseconds(3000));
		});
		const PresentLoop loop(port, [&](const ifr::ArmedInspection& armed, DeferredChecks& deferred) {
			port.SendPart(armed, ipc::InspectSection::Metrics, ipc::InspectStatus::Ok, 0, R"({"first":true})");
			port.SendPart(armed, ipc::InspectSection::Metrics, ipc::InspectStatus::Ok, 0, R"({"first":false})");
			port.SendPart(armed, ipc::InspectSection::SurfaceOverlay, ipc::InspectStatus::Unavailable, 0, "unasked");
			port.SendPart(armed, ipc::InspectSection::SurfaceComposed, ipc::InspectStatus::Ok, 0, "{}");
			const ipc::InspectSurface header{.requestId = armed.requestId,
											 .surface = armed.surface,
											 .serial = armed.serial,
											 .width = 1,
											 .height = 1,
											 .rowPitch = 4,
											 .layout = ipc::PixelLayout::Bgra8,
											 .bytes = 4};
			ipc::InspectSurface huge = header;
			huge.section = ipc::InspectSection::SurfaceSwapchain;
			huge.width = 70000;
			huge.rowPitch = 280000;
			huge.bytes = 280000;
			PMON_DEFERRED_CHECK(deferred, port.SendSurface(huge, pixels.Get()) == ipc::EmitResult::Sent);
			ipc::InspectSurface mismatched = header;
			mismatched.section = ipc::InspectSection::SurfaceComposed;
			mismatched.bytes = 1ull << 40;
			PMON_DEFERRED_CHECK(deferred, port.SendSurface(mismatched, pixels.Get()) == ipc::EmitResult::Sent);
		});
		const insp::InspectionResult inspected = result.get();
		REQUIRE(inspected.sections.size() == 3);
		CHECK(inspected.sections[0].ok);
		CHECK(inspected.sections[0].body == R"({"first":true})");
		CHECK_FALSE(inspected.sections[1].ok);
		CHECK(inspected.sections[1].reason.starts_with("invalid surface record: surface extent 70000x1"));
		CHECK_FALSE(inspected.sections[2].ok);
		CHECK(inspected.sections[2].reason.starts_with("invalid surface record: surface row pitch 4"));
		CHECK(recorder.inspection.Stats().ignored == 5);
		CHECK(recorder.inspection.Stats().surfaces == 0);
	}
	SECTION("the request ends early when the connection that armed it goes away")
	{
		std::future<insp::InspectionResult> result;
		{
			ipc::ClientRuntime otherRuntime(ClientConfigFor(recorder.reactor.SocketSpec()));
			ifr::InspectionPort other(otherRuntime, true);
			other.OnPresentStarting(ifr::PresentStarting{.surface = 9, .serial = 0});
			REQUIRE(WaitFor([&] { return recorder.inspection.Stats().openConnections == 2; }));
			result = std::async(std::launch::async, [&] {
				return recorder.inspection.Inspect(pid, (uint32_t)ipc::InspectSection::Metrics, dir.path,
												   chro::milliseconds(20000));
			});
			const PresentLoop loop(other, [](const ifr::ArmedInspection&, DeferredChecks&) {});
			REQUIRE(WaitFor([&] { return recorder.inspection.Stats().armed == 1; }));
		}
		const auto started = chro::steady_clock::now();
		const insp::InspectionResult inspected = result.get();
		CHECK(chro::steady_clock::now() - started < chro::seconds(10));
		CHECK(inspected.armed);
		REQUIRE(inspected.sections.size() == 1);
		CHECK(inspected.sections[0].reason == "the graphics runtime disconnected before answering");
	}
	SECTION("a pid without an inspection connection is reported at once")
	{
		const insp::InspectionResult inspected = recorder.inspection.Inspect(
			pid + 100000, (uint32_t)ipc::InspectSection::Metrics, dir.path, chro::milliseconds(3000));
		CHECK(inspected.postedTo == 0);
		CHECK_FALSE(inspected.armed);
		REQUIRE(inspected.sections.size() == 1);
		CHECK(inspected.sections[0].reason == "the process has no inspection connection");
	}
}

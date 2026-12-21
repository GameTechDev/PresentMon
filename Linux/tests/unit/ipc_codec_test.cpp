// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/RecorderReactor.h>
#include <Ipc/RecordDeclaration.h>
#include <Ipc/PacketCodec.h>
#include <Ipc/RawEvent.h>
#include <Ipc/RemoteControl.h>
#include <Ipc/Wire.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <type_traits>
#include <vector>

namespace ipc = pmon::lin::ipc;
using ipc::ChannelKind;
using ipc::PacketHeader;
using ipc::PacketReader;

namespace {
/// Codec test payload.
struct CodecEvent
{
	uint64_t value = 0;
	uint32_t tag = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(value, tag);
	}
};
} // namespace

template <>
struct pmon::lin::ipc::RawEventTraits<CodecEvent>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = 0x0F01;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};

namespace {
[[nodiscard]] std::string Hex_(const std::span<const std::byte> bytes)
{
	std::string out;
	for (const std::byte b : bytes) {
		out += std::format("{:02x}", (unsigned)b);
	}
	return out;
}

[[nodiscard]] std::vector<std::byte> Unhex_(const std::string& hex)
{
	std::vector<std::byte> out;
	for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
		out.push_back((std::byte)std::stoi(hex.substr(i, 2), nullptr, 16));
	}
	return out;
}

/// Hello with every field set to a distinct value.
[[nodiscard]] ipc::Hello SampleHello_()
{
	ipc::Hello hello{
		.channel = ChannelKind::Frame,
		.api = ipc::GraphicsApi::Vulkan,
		.pid = 1234,
		.forkGeneration = 0,
		.frameworkInstanceId = 0x0102030405060708ULL,
		.build = {},
	};
	hello.build.hash = 0x1122334455667788ULL;
	hello.build.label = ipc::BoundedString<96>(std::string("test"));
	return hello;
}

/// Golden Hello datagram: endianness tag, PacketHeader (magic, version 1, Connection, Hello, flags, sequence 7),
/// then Hello (Frame, Vulkan, pid 1234, generation 0, instance, build hash, label "test").
constexpr const char* kGoldenHelloHex = "01"
										"504d4950"
										"06000000"
										"0100"
										"0100"
										"0000"
										"0700000000000000"
										"0200"
										"01"
										"d2040000"
										"00000000"
										"0807060504030201"
										"8877665544332211"
										"0400"
										"74657374";
} // namespace

TEST_CASE("ipc codec: Hello encodes to the golden bytes and back", "[unit][ci][ipc]")
{
	const PacketHeader header{
		.channel = ChannelKind::Connection,
		.messageType = (uint16_t)ipc::TransportMessage::Hello,
		.sequence = 7,
	};
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(header, SampleHello_());
	CHECK(Hex_(bytes) == kGoldenHelloHex);

	std::array<std::byte, 512> fixed{};
	const std::size_t size = ipc::EncodePacket(fixed, header, SampleHello_());
	REQUIRE(size == bytes.size());
	CHECK(Hex_(std::span<const std::byte>(fixed.data(), size)) == kGoldenHelloHex);

	const std::vector<std::byte> golden = Unhex_(kGoldenHelloHex);
	PacketReader reader(golden);
	const PacketHeader decodedHeader = reader.Read<PacketHeader>();
	const ipc::Hello decoded = reader.Read<ipc::Hello>();
	reader.ExpectEnd();
	CHECK(decodedHeader.magic == ipc::kPacketMagic);
	CHECK(decodedHeader.protocolVersion == ipc::kProtocolVersion);
	CHECK(decodedHeader.sequence == 7);
	CHECK(decoded.channel == ChannelKind::Frame);
	CHECK(decoded.pid == 1234);
	CHECK(decoded.frameworkInstanceId == 0x0102030405060708ULL);
	CHECK(decoded.build.hash == 0x1122334455667788ULL);
	CHECK(decoded.build.label.Str() == "test");
}

TEST_CASE("ipc codec: Dropped record golden bytes", "[unit][ci][ipc]")
{
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		PacketHeader{
			.channel = ChannelKind::Connection, .messageType = (uint16_t)ipc::TransportMessage::Dropped, .sequence = 3},
		ipc::DroppedReport{.messageType = 0x0104, .count = 5});
	CHECK(Hex_(bytes) == "01504d4950060000000100030000000300000000000000"
						 "04010500000000000000");
}

TEST_CASE("ipc codec: remote control request round-trips every field", "[unit][ci][ipc][remote]")
{
	const ipc::RemoteControlRequest request{
		.requestId = 42,
		.client = ipc::BoundedString<64>("presentmon dump"),
		.artifactDir = ipc::LongText{std::string("/tmp/bundle")},
		.artifactPrefix = ipc::LongText{std::string("run1_")},
		.command = ipc::RemoteCommand::Dump,
		.sections = 0x1f,
		.bestEffort = true,
	};
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::RemoteControl, .messageType = ipc::kRemoteControlRequest, .sequence = 5},
		request);
	PacketReader reader(bytes);
	const PacketHeader header = reader.Read<PacketHeader>();
	const ipc::RemoteControlRequest decoded = reader.Read<ipc::RemoteControlRequest>();
	reader.ExpectEnd();
	CHECK(header.messageType == ipc::kRemoteControlRequest);
	CHECK(decoded.requestId == 42);
	CHECK(decoded.client.Str() == "presentmon dump");
	CHECK(decoded.artifactDir.value == "/tmp/bundle");
	CHECK(decoded.artifactPrefix.value == "run1_");
	CHECK(decoded.command == ipc::RemoteCommand::Dump);
	CHECK(decoded.sections == 0x1f);
	CHECK(decoded.bestEffort);
}

TEST_CASE("ipc codec: LongText rejects oversize text instead of truncating", "[unit][ci][ipc]")
{
	SECTION("text at the limit round-trips intact")
	{
		const ipc::LongText text{std::string(ipc::kLongTextMaxBytes, 'x')};
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(text);
		PacketReader reader(bytes);
		const ipc::LongText decoded = reader.Read<ipc::LongText>();
		reader.ExpectEnd();
		CHECK(decoded.value == text.value);
	}
	SECTION("text over the limit is rejected on encode")
	{
		const ipc::LongText text{std::string(ipc::kLongTextMaxBytes + 1, 'x')};
		CHECK_THROWS_AS(ipc::EncodePacketToVector(text), cereal::Exception);

		std::vector<std::byte> fixed(ipc::kLongTextMaxBytes + 64);
		CHECK(ipc::EncodePacket(fixed, text) == 0);
	}
}

TEST_CASE("ipc codec: records round-trip", "[unit][ci][ipc]")
{
	ipc::Welcome welcome{
		.status = ipc::WelcomeStatus::BuildMismatch, .recorderPid = 77, .connectionId = 9, .recorderBuild = {}};
	welcome.recorderBuild = ipc::LocalBuildIdentity();
	const std::vector<std::byte> bytes =
		ipc::EncodePacketToVector(PacketHeader{.channel = ChannelKind::Connection}, welcome);
	PacketReader reader(bytes);
	(void)reader.Read<PacketHeader>();
	const ipc::Welcome decoded = reader.Read<ipc::Welcome>();
	reader.ExpectEnd();
	CHECK(decoded.status == ipc::WelcomeStatus::BuildMismatch);
	CHECK(decoded.recorderPid == 77);
	CHECK(decoded.connectionId == 9);
	CHECK(decoded.recorderBuild.hash == welcome.recorderBuild.hash);
	CHECK(decoded.recorderBuild.label == welcome.recorderBuild.label);
}

TEST_CASE("ipc codec: encoding into a too-small buffer reports 0", "[unit][ci][ipc]")
{
	std::array<std::byte, 16> small{};
	CHECK(ipc::EncodePacket(small, PacketHeader{}, SampleHello_()) == 0);
}

TEST_CASE("ipc codec: decode failures throw DecodeError", "[unit][ci][ipc]")
{
	const std::vector<std::byte> golden = Unhex_(kGoldenHelloHex);

	SECTION("empty datagram") { CHECK_THROWS_AS(PacketReader(std::span<const std::byte>{}), ipc::DecodeError); }
	SECTION("truncated payload")
	{
		PacketReader reader(std::span<const std::byte>(golden).first(golden.size() - 2));
		(void)reader.Read<PacketHeader>();
		CHECK_THROWS_AS(reader.Read<ipc::Hello>(), ipc::DecodeError);
	}
	SECTION("trailing data")
	{
		std::vector<std::byte> extended = golden;
		extended.push_back(std::byte{0});
		PacketReader reader(extended);
		(void)reader.Read<PacketHeader>();
		(void)reader.Read<ipc::Hello>();
		CHECK_FALSE(reader.AtEnd());
		CHECK(reader.Remaining() == 1);
		CHECK_THROWS_AS(reader.ExpectEnd(), ipc::DecodeError);
	}
	SECTION("bounded string longer than its capacity")
	{
		std::vector<std::byte> corrupt = golden;
		// Label length (uint16 after the build hash) set to 0xffff.
		corrupt[corrupt.size() - 6] = std::byte{0xff};
		corrupt[corrupt.size() - 5] = std::byte{0xff};
		PacketReader reader(corrupt);
		(void)reader.Read<PacketHeader>();
		CHECK_THROWS_AS(reader.Read<ipc::Hello>(), ipc::DecodeError);
	}
}

TEST_CASE("ipc codec: StampPacketSequence rewrites only the sequence", "[unit][ci][ipc]")
{
	std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01, .flags = 0, .sequence = 1},
		CodecEvent{.value = 42, .tag = 7});
	REQUIRE(ipc::StampPacketSequence(bytes, 0x1234));
	PacketReader reader(bytes);
	const PacketHeader header = reader.Read<PacketHeader>();
	const CodecEvent event = reader.Read<CodecEvent>();
	reader.ExpectEnd();
	CHECK(header.sequence == 0x1234);
	CHECK(header.messageType == 0x0F01);
	CHECK(event.value == 42);
	CHECK(event.tag == 7);

	std::array<std::byte, 4> tooShort{};
	CHECK_FALSE(ipc::StampPacketSequence(tooShort, 1));
}

TEST_CASE("ipc codec: RawEventDispatcher decodes single records and batches", "[unit][ci][ipc]")
{
	ipc::RawEventDispatcher dispatcher;
	std::vector<uint64_t> values;
	dispatcher.Register<CodecEvent>(
		[&](const ipc::ConnectionInfo&, const ipc::RawEventHeader& header, const CodecEvent& event) {
			values.push_back(event.value);
			CHECK(header.pid == 99);
		});
	const ipc::RawEventHeader eventHeader{.pid = 99};
	const ipc::ConnectionInfo connection{};

	SECTION("single record")
	{
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
			PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01}, eventHeader, CodecEvent{.value = 1});
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		CHECK(dispatcher.Dispatch(connection, header, reader));
		reader.ExpectEnd();
		CHECK(values == std::vector<uint64_t>{1});
	}
	SECTION("batch")
	{
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
			PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01, .flags = ipc::kPacketFlagBatch},
			eventHeader, CodecEvent{.value = 1}, eventHeader, CodecEvent{.value = 2}, eventHeader,
			CodecEvent{.value = 3});
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		CHECK(dispatcher.Dispatch(connection, header, reader));
		reader.ExpectEnd();
		CHECK(values == std::vector<uint64_t>{1, 2, 3});
	}
	SECTION("unregistered message type")
	{
		const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
			PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F02}, eventHeader, CodecEvent{.value = 1});
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		CHECK_FALSE(dispatcher.Dispatch(connection, header, reader));
		CHECK(values.empty());
	}
	SECTION("single record with a truncated payload")
	{
		const std::vector<std::byte> bytes =
			ipc::EncodePacketToVector(PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01}, eventHeader);
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		CHECK_THROWS_AS((void)dispatcher.Dispatch(connection, header, reader), ipc::DecodeError);
	}
}

TEST_CASE("ipc codec: RawEventDispatcher unregister removes only its own handler", "[unit][ci][ipc]")
{
	ipc::RawEventDispatcher dispatcher;
	std::vector<uint64_t> first;
	std::vector<uint64_t> second;
	const uint64_t firstToken =
		dispatcher.Register<CodecEvent>([&](const ipc::ConnectionInfo&, const ipc::RawEventHeader&,
											const CodecEvent& event) { first.push_back(event.value); });
	const uint64_t secondToken =
		dispatcher.Register<CodecEvent>([&](const ipc::ConnectionInfo&, const ipc::RawEventHeader&,
											const CodecEvent& event) { second.push_back(event.value); });
	CHECK(firstToken != secondToken);

	const ipc::RawEventHeader eventHeader{.pid = 99};
	const ipc::ConnectionInfo connection{};
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01}, eventHeader, CodecEvent{.value = 1});
	const auto dispatchOnce = [&]() {
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		return dispatcher.Dispatch(connection, header, reader);
	};

	// One handler runs per message type: the first registered one that is still live.
	CHECK(dispatchOnce());
	CHECK(first == std::vector<uint64_t>{1});
	CHECK(second.empty());

	dispatcher.Unregister(firstToken);
	dispatcher.Unregister(firstToken);
	CHECK(dispatchOnce());
	CHECK(first == std::vector<uint64_t>{1});
	CHECK(second == std::vector<uint64_t>{1});

	dispatcher.Unregister(secondToken);
	CHECK_FALSE(dispatchOnce());
	CHECK(second == std::vector<uint64_t>{1});
}

namespace {
/// Test-only payload declared through the process-wide registry; message type 0x0F70 is used by no other test.
struct DeclaredRecord
{
	/// Payload value.
	uint32_t value = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(value);
	}
};
} // namespace

template <>
struct pmon::lin::ipc::RawEventTraits<DeclaredRecord>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = 0x0F70;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};

namespace {
const bool kDeclaredRecordRegistered = ipc::RegisterRecordDeclaration<DeclaredRecord>();
} // namespace

TEST_CASE("ipc codec: declared record types are decoded and dropped until a live handler takes them", "[unit][ci][ipc]")
{
	ipc::RawEventDispatcher dispatcher;
	dispatcher.Declare<CodecEvent>();
	dispatcher.Declare<CodecEvent>(); // idempotent: one declaration per message type
	std::vector<uint64_t> values;
	const ipc::ConnectionInfo connection{};
	const ipc::RawEventHeader eventHeader{.pid = 99};
	const auto dispatchBytes = [&](const std::vector<std::byte>& bytes) {
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		const bool known = dispatcher.Dispatch(connection, header, reader);
		reader.ExpectEnd();
		return known;
	};

	const std::vector<std::byte> single = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01}, eventHeader, CodecEvent{.value = 1});
	CHECK(dispatchBytes(single));
	CHECK(dispatcher.UndeliveredRecords() == 1);

	const std::vector<std::byte> batch = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01, .flags = ipc::kPacketFlagBatch}, eventHeader,
		CodecEvent{.value = 2}, eventHeader, CodecEvent{.value = 3});
	CHECK(dispatchBytes(batch));
	CHECK(dispatcher.UndeliveredRecords() == 3);
	CHECK(values.empty());

	// A malformed declared payload still throws, as it does for a live handler.
	const std::vector<std::byte> truncated =
		ipc::EncodePacketToVector(PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01}, eventHeader);
	PacketReader truncatedReader(truncated);
	const PacketHeader truncatedHeader = truncatedReader.Read<PacketHeader>();
	CHECK_THROWS_AS((void)dispatcher.Dispatch(connection, truncatedHeader, truncatedReader), ipc::DecodeError);
}

TEST_CASE("ipc codec: undelivered records are counted per declared message type", "[unit][ci][ipc]")
{
	ipc::RawEventDispatcher dispatcher;
	dispatcher.Declare<CodecEvent>();
	dispatcher.Declare<DeclaredRecord>();
	const ipc::RawEventHeader eventHeader{.pid = 99};
	const ipc::ConnectionInfo connection{};
	const auto dispatchBytes = [&](const std::vector<std::byte>& bytes) {
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		const bool known = dispatcher.Dispatch(connection, header, reader);
		reader.ExpectEnd();
		return known;
	};
	const auto countOf = [&](const uint16_t messageType) {
		const std::vector<ipc::UndeliveredTypeCount> counts = dispatcher.UndeliveredByType();
		const auto found = std::ranges::find(counts, messageType, &ipc::UndeliveredTypeCount::messageType);
		REQUIRE(found != counts.end());
		return found->records;
	};

	// Every declared type is listed from the start, with no drops yet.
	CHECK(countOf(0x0F01) == 0);
	CHECK(countOf(0x0F70) == 0);

	const std::vector<std::byte> batch = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01, .flags = ipc::kPacketFlagBatch}, eventHeader,
		CodecEvent{.value = 1}, eventHeader, CodecEvent{.value = 2});
	CHECK(dispatchBytes(batch));
	const std::vector<std::byte> record = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F70}, eventHeader, DeclaredRecord{.value = 3});
	CHECK(dispatchBytes(record));
	CHECK(countOf(0x0F01) == 2);
	CHECK(countOf(0x0F70) == 1);
	CHECK(dispatcher.UndeliveredRecords() == 3);

	// A live handler takes its type over the declaration, so that type stops counting drops.
	std::vector<uint64_t> live;
	const uint64_t token =
		dispatcher.Register<CodecEvent>([&](const ipc::ConnectionInfo&, const ipc::RawEventHeader&,
											const CodecEvent& event) { live.push_back(event.value); });
	CHECK(dispatchBytes(ipc::EncodePacketToVector(PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01},
												  eventHeader, CodecEvent{.value = 4})));
	CHECK(live == std::vector<uint64_t>{4});
	CHECK(countOf(0x0F01) == 2);
	dispatcher.Unregister(token);
}

TEST_CASE("ipc codec: a live handler takes precedence over a declaration in either order", "[unit][ci][ipc]")
{
	std::vector<uint64_t> declaredFirst;
	std::vector<uint64_t> registeredFirst;
	ipc::RawEventDispatcher first;
	first.Declare<CodecEvent>();
	const uint64_t firstToken =
		first.Register<CodecEvent>([&](const ipc::ConnectionInfo&, const ipc::RawEventHeader&,
									   const CodecEvent& event) { declaredFirst.push_back(event.value); });
	ipc::RawEventDispatcher second;
	const uint64_t secondToken =
		second.Register<CodecEvent>([&](const ipc::ConnectionInfo&, const ipc::RawEventHeader&,
										const CodecEvent& event) { registeredFirst.push_back(event.value); });
	second.Declare<CodecEvent>();

	const ipc::RawEventHeader eventHeader{.pid = 99};
	const ipc::ConnectionInfo connection{};
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F01}, eventHeader, CodecEvent{.value = 5});
	const auto dispatchOnce = [&](ipc::RawEventDispatcher& dispatcher) {
		PacketReader reader(bytes);
		const PacketHeader header = reader.Read<PacketHeader>();
		return dispatcher.Dispatch(connection, header, reader);
	};
	CHECK(dispatchOnce(first));
	CHECK(dispatchOnce(second));
	CHECK(declaredFirst == std::vector<uint64_t>{5});
	CHECK(registeredFirst == std::vector<uint64_t>{5});
	CHECK(first.UndeliveredRecords() == 0);
	CHECK(second.UndeliveredRecords() == 0);

	// Unregistering the live handler leaves the declaration, which drops the record instead of rejecting it.
	second.Unregister(secondToken);
	CHECK(dispatchOnce(second));
	CHECK(second.UndeliveredRecords() == 1);
	CHECK(registeredFirst == std::vector<uint64_t>{5});
	first.Unregister(firstToken);
	CHECK(dispatchOnce(first));
	CHECK(first.UndeliveredRecords() == 1);
}

TEST_CASE("ipc codec: record declarations reach only dispatchers of their channel", "[unit][ci][ipc]")
{
	ipc::RawEventDispatcher frame;
	ipc::DeclareRecords(ChannelKind::Frame, frame);
	ipc::RawEventDispatcher overlay;
	ipc::DeclareRecords(ChannelKind::Overlay, overlay);
	const ipc::RawEventHeader eventHeader{.pid = 7};
	const std::vector<std::byte> bytes = ipc::EncodePacketToVector(
		PacketHeader{.channel = ChannelKind::Frame, .messageType = 0x0F70}, eventHeader, DeclaredRecord{.value = 3});
	PacketReader frameReader(bytes);
	const PacketHeader frameHeader = frameReader.Read<PacketHeader>();
	CHECK(frame.Dispatch(ipc::ConnectionInfo{}, frameHeader, frameReader));
	CHECK(frame.UndeliveredRecords() == 1);
	PacketReader overlayReader(bytes);
	const PacketHeader overlayHeader = overlayReader.Read<PacketHeader>();
	CHECK_FALSE(overlay.Dispatch(ipc::ConnectionInfo{}, overlayHeader, overlayReader));
}

TEST_CASE("ipc wire: channel limits and tokens", "[unit][ci][ipc]")
{
	CHECK(ipc::MaxDatagramBytes(ChannelKind::Frame) == 512);
	CHECK(ipc::MaxDatagramBytes(ChannelKind::Overlay) == 4096);
	CHECK(ipc::MaxDatagramBytes(ChannelKind::RemoteControl) == 65536);
	CHECK(ipc::MaxDatagramBytes(ChannelKind::Inspection) == 65536);
	CHECK(ipc::IsKnownChannelKind(ChannelKind::RemoteControl));
	CHECK(ipc::IsKnownChannelKind(ChannelKind::Inspection));
	CHECK(std::string(ipc::ChannelKindToken(ChannelKind::Inspection)) == "inspection");
	CHECK_FALSE(ipc::IsKnownChannelKind((ChannelKind)42));
	CHECK(std::string(ipc::ChannelKindToken(ChannelKind::Overlay)) == "overlay");
	CHECK(std::string(ipc::ChannelKindToken((ChannelKind)42)) == "unknown");
	CHECK(std::string(ipc::WelcomeStatusToken(ipc::WelcomeStatus::BuildMismatch)) == "build_mismatch");
	CHECK(std::string(ipc::GraphicsApiToken(ipc::GraphicsApi::Vulkan)) == "vulkan");
}

TEST_CASE("ipc wire: build identity depends on the test salt", "[unit][ci][ipc]")
{
	const ipc::BuildIdentity local = ipc::LocalBuildIdentity();
	CHECK(local.hash != 0);
	CHECK(local.hash == ipc::LocalBuildIdentity().hash);
	const ipc::BuildIdentity salted = ipc::LocalBuildIdentity("mismatch");
	CHECK(salted.hash != local.hash);
	CHECK(salted.label.Str().find("salt=mismatch") != std::string::npos);
}

TEST_CASE("ipc codec: PacketReader rejects temporary datagram buffers at compile time", "[unit][ci][ipc]")
{
	static_assert(!std::is_constructible_v<PacketReader, std::vector<std::byte>&&>,
				  "PacketReader must not view a temporary buffer");
	static_assert(std::is_constructible_v<PacketReader, const std::vector<std::byte>&>,
				  "PacketReader must still accept a named buffer");
	SUCCEED();
}

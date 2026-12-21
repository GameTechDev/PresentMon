// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <nlohmann/json.hpp>

#include "RemoteControlServer.h"
#include "SessionIpcListener.h"

#include <Ipc/RemoteControl.h>
#include <Ipc/RecorderReactor.h>
#include <Session/Commands.h>
#include <Session/SessionCaptureOutputs.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <format>
#include <sstream>
#include <string>

#include <unistd.h>

namespace fs = std::filesystem;
namespace ipc = pmon::lin::ipc;
namespace ses = pmon::lin::ses;
using json = nlohmann::json;

namespace {
/// Every inspection section bit.
constexpr uint32_t kAllSections =
	(uint32_t)ipc::InspectSection::UiTree | (uint32_t)ipc::InspectSection::Metrics | ipc::kInspectSurfaceSections;

/// Per-test scratch directory, removed on destruction.
struct ScratchDir_
{
	/// Directory path.
	fs::path path;

	/// Creates an empty unique scratch directory.
	explicit ScratchDir_(const std::string& tag)
		: path(fs::temp_directory_path() / std::format("pmon-remote-test-{}-{}", tag, getpid()))
	{
		fs::remove_all(path);
		fs::create_directories(path);
	}

	/// Removes the scratch directory.
	~ScratchDir_()
	{
		std::error_code ec;
		fs::remove_all(path, ec);
	}
};

/// One request of `command` for `sections` that writes into `artifactDir` with the empty prefix.
[[nodiscard]] ipc::RemoteControlRequest Request_(
	const fs::path& artifactDir, const ipc::RemoteCommand command = ipc::RemoteCommand::Snapshot,
	const uint32_t sections = (uint32_t)ipc::InspectSection::SurfaceComposed, const bool bestEffort = false)
{
	return ipc::RemoteControlRequest{
		.requestId = 7,
		.client = ipc::BoundedString<64>("unit test"),
		.artifactDir = ipc::LongText{artifactDir.string()},
		.command = command,
		.sections = sections,
		.bestEffort = bestEffort,
	};
}

/// The unavailable entry of `section` in an answer, or null.
[[nodiscard]] const json* UnavailableFor_(const json& document, const std::string& section)
{
	for (const json& failure : document["inspection"]["unavailable"]) {
		if (failure["section"] == section) {
			return &failure;
		}
	}
	return nullptr;
}

/// Remote control spec of this process's capture, found by auto-discovery. Other test processes may listen too, so
/// only this pid's endpoint is taken.
[[nodiscard]] std::string OwnEndpoint_()
{
	const std::string head = std::format("@pmon/remote/{}/", getpid());
	for (const std::string& spec : ipc::DiscoverRemoteControlEndpoints()) {
		if (spec.starts_with(head)) {
			return spec;
		}
	}
	return {};
}
} // namespace

TEST_CASE("Remote control is found by auto-discovery without a discovery file", "[unit][ci][remote]")
{
	ses::SessionIpcListener listener(false);
	listener.EnableRemoteControl(ses::RemotePolicy{.agentMode = false, .overlay = false});
	listener.Start();

	const std::string spec = OwnEndpoint_();
	REQUIRE_FALSE(spec.empty());
	CHECK(spec.starts_with(std::format("@pmon/remote/{}/", getpid())));
}

TEST_CASE("Remote control dump reports endpoint identity and an unavailable presenter", "[unit][ci][remote][ipc]")
{
	const ScratchDir_ dir("dump");
	ses::SessionIpcListener listener(false);
	listener.EnableRemoteControl(ses::RemotePolicy{.agentMode = true, .overlay = false});
	listener.Start();

	const std::string spec = OwnEndpoint_();
	REQUIRE_FALSE(spec.empty());

	// Best effort over every section without --overlay: the overlay sections are refused, and the surfaces wait for a
	// present that never comes.
	ipc::RemoteControlClient client(spec);
	const json document =
		json::parse(client.RequestDocument(Request_(dir.path, ipc::RemoteCommand::Dump, kAllSections, true), 5000));
	CHECK(document["manifest"]["schema"] == "pmon.dump");
	CHECK(document["manifest"]["schema_version"] == 1);
	CHECK(document["manifest"]["request_id"] == 7);
	CHECK(document["manifest"]["recorder"]["pid"] == getpid());
	CHECK(document["manifest"]["recorder"]["capture_socket"] == listener.SocketSpec());
	CHECK(document["inspection"]["armed"] == false);
	CHECK(document["inspection"]["pid"].is_null());
	REQUIRE(document["inspection"]["unavailable"].size() == 5);
	for (const char* section : {"ui_tree", "metrics", "overlay"}) {
		const json* failure = UnavailableFor_(document, section);
		REQUIRE(failure != nullptr);
		CHECK((*failure)["reason"] == "needs --overlay");
	}
	for (const char* section : {"swapchain", "composed"}) {
		const json* failure = UnavailableFor_(document, section);
		REQUIRE(failure != nullptr);
		CHECK((*failure)["reason"] == "no presenter process is locked yet");
	}
	// Metrics were not granted, so the document carries no metrics block and no UI tree.
	CHECK_FALSE(document.contains("metrics"));
	CHECK_FALSE(document.contains("ui_tree"));
}

TEST_CASE("Remote control refuses dump without agent mode and serves the composed snapshot", "[unit][ci][remote][ipc]")
{
	const ScratchDir_ dir("snapshot-only");
	ses::SessionIpcListener listener(false);
	listener.EnableRemoteControl(ses::RemotePolicy{.agentMode = false, .overlay = false});
	listener.Start();
	ipc::RemoteControlClient client(OwnEndpoint_());

	const uint32_t composed = (uint32_t)ipc::InspectSection::SurfaceComposed;
	const json refused =
		json::parse(client.RequestDocument(Request_(dir.path, ipc::RemoteCommand::Dump, composed), 5000));
	CHECK(refused["error"] == "dump requires --agent-mode");
	CHECK_FALSE(refused.contains("manifest"));

	// The snapshot answers the composed image; no presenter is locked here, so it reports why it waits.
	const json snapshot =
		json::parse(client.RequestDocument(Request_(dir.path, ipc::RemoteCommand::Snapshot, composed), 5000));
	CHECK_FALSE(snapshot.contains("error"));
	REQUIRE(snapshot["inspection"]["unavailable"].size() == 1);
	CHECK(snapshot["inspection"]["unavailable"][0]["section"] == "composed");
	CHECK(snapshot["inspection"]["unavailable"][0]["reason"] == "no presenter process is locked yet");
}

TEST_CASE("Remote control snapshot refuses every section but the composed image", "[unit][ci][remote][ipc]")
{
	const ScratchDir_ dir("snapshot-strict");
	ses::SessionIpcListener listener(false);
	listener.EnableRemoteControl(ses::RemotePolicy{.agentMode = true, .overlay = true});
	listener.Start();
	ipc::RemoteControlClient client(OwnEndpoint_());

	const json refused = json::parse(client.RequestDocument(
		Request_(dir.path, ipc::RemoteCommand::Snapshot, (uint32_t)ipc::InspectSection::SurfaceSwapchain), 5000));
	REQUIRE(refused.contains("error"));
	CHECK_THAT(refused["error"].get<std::string>(), Catch::Matchers::ContainsSubstring("swapchain"));
}

TEST_CASE("Remote control refuses a file prefix with a directory part before any capture", "[unit][ci][remote][ipc]")
{
	const ScratchDir_ dir("prefix-slash");
	ses::SessionIpcListener listener(false);
	listener.EnableRemoteControl(ses::RemotePolicy{.agentMode = false, .overlay = false});
	listener.Start();
	ipc::RemoteControlClient client(OwnEndpoint_());

	ipc::RemoteControlRequest request = Request_(dir.path);
	request.artifactPrefix = ipc::LongText{std::string("sub/run_")};
	const json document = json::parse(client.RequestDocument(request, 5000));
	REQUIRE(document["inspection"]["unavailable"].size() == 1);
	CHECK(document["inspection"]["unavailable"][0]["section"] == "composed");
	CHECK(document["inspection"]["unavailable"][0]["reason"] == "the request file prefix contains a path separator");
	CHECK_FALSE(document["inspection"]["armed"].get<bool>());
}

TEST_CASE("Several live captures are refused with each pid and no endpoint is picked", "[unit][ci][remote][cli]")
{
	const ScratchDir_ dir("multi");
	ses::SessionIpcListener first(false);
	first.EnableRemoteControl(ses::RemotePolicy{.agentMode = false, .overlay = false});
	first.Start();
	ses::SessionIpcListener second(false);
	second.EnableRemoteControl(ses::RemotePolicy{.agentMode = false, .overlay = false});
	second.Start();

	ses::SnapshotCommandOptions options{};
	options.outName = dir.path / "shot";
	std::ostringstream out;
	try {
		ses::RunSnapshotCommand(options, out);
		FAIL("snapshot picked one of several live captures");
	} catch (const ses::SessionError& e) {
		CHECK_THAT(e.what(), Catch::Matchers::ContainsSubstring("captures are listening"));
		CHECK_THAT(e.what(), Catch::Matchers::ContainsSubstring(std::format("pid {}:", getpid())));
	}
	CHECK(out.str().empty());
}

TEST_CASE("Dump with no item selected fails before it contacts an endpoint", "[unit][ci][remote][cli]")
{
	const ScratchDir_ dir("dump-empty");
	std::ostringstream out;
	ses::DumpCommandOptions options{};
	options.outName = dir.path / "dump";
	CHECK_THROWS_AS(ses::RunDumpCommand(options, out), ses::SessionError);
	CHECK(out.str().empty());
	CHECK_FALSE(fs::exists(dir.path / "dump_manifest.json"));
}

TEST_CASE("Remote control client reports an endpoint from another build", "[unit][ci][remote][ipc]")
{
	ipc::RecorderReactorOptions options{};
	options.name = "remote";
	options.socketPrefix = ipc::kRemoteControlSocketPrefix;
	options.build = ipc::LocalBuildIdentity("other build");
	ipc::RecorderReactor reactor(options);
	reactor.Start();
	try {
		ipc::RemoteControlClient client(reactor.SocketSpec());
		FAIL("client accepted by a recorder from another build");
	} catch (const ipc::RemoteControlError& e) {
		CHECK_THAT(e.what(), Catch::Matchers::ContainsSubstring("build_mismatch"));
	}
	reactor.Stop();

	CHECK_THROWS_AS(ipc::RemoteControlClient("@pmon/remote/0/none"), ipc::RemoteControlError);
	CHECK_THROWS_AS(ipc::RemoteControlClient("not-abstract"), ipc::RemoteControlError);
}

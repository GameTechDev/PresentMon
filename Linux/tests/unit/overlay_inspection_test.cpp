// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "OverlayChannelHandler.h"
#include <OverlaySession.h>

#include <Inspection/InspectionChannelHandler.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Framework.h>

#include <Ipc/RecorderReactor.h>

#include "unit_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace ipc = pmon::lin::ipc;
namespace ovl = pmon::lin::ovl;
namespace ifr = pmon::lin::ifr;
namespace ui = pmon::lin::ui;
namespace insp = pmon::lin::insp;
namespace chro = std::chrono;
using json = nlohmann::json;

namespace {
using unit_test::WaitFor;

/// Started reactor with overlay and inspection handlers.
struct InspectionRecorder
{
	InspectionRecorder()
	{
		reactor.AddHandler(overlay);
		reactor.AddHandler(inspection);
		reactor.Start();
	}
	~InspectionRecorder() { reactor.Stop(); }
	InspectionRecorder(const InspectionRecorder&) = delete;
	InspectionRecorder& operator=(const InspectionRecorder&) = delete;

	ipc::RecorderReactor reactor;
	ovl::OverlayChannelHandler overlay{reactor};
	insp::InspectionChannelHandler inspection{reactor};
};

/// injected framework runtime of this process connected to `spec`, answering inspection requests.
ifr::FrameworkConfig ConfigFor_(const std::string& spec)
{
	return ifr::FrameworkConfig{
		.api = ipc::GraphicsApi::Vulkan,
		.modules = {ifr::kOverlayModule, ifr::kInspectionModule},
		.ipc =
			ipc::ClientConfig{
				.socketSpec = spec,
				.api = ipc::GraphicsApi::Vulkan,
				.build = ipc::LocalBuildIdentity(),
			},
	};
}

/// Plays the application's present loop on surface 3: arm inspection, then one overlay frame per present.
class FrameLoop
{
public:
	FrameLoop(ifr::Framework& runtime, ovl::OverlaySession& session)
		: thread_([&runtime, &session, this] {
			uint64_t serial = 0;
			while (!stop_.load()) {
				++serial;
				const int64_t nowNs = (int64_t)serial * 10'000'000;
				runtime.Services().Inspection().OnPresentStarting(
					ifr::PresentStarting{.surface = 3, .serial = serial, .startNs = nowNs});
				if (session.BeginFrame() &&
					session.RenderFrame(ovl::OverlayFrameTarget{
						.surface = 3, .presentSerial = serial, .width = 1280, .height = 720, .nowNs = nowNs}) !=
						nullptr) {
					session.FrameDone(serial, true);
				}
				std::this_thread::sleep_for(chro::milliseconds(2));
			}
		})
	{}
	~FrameLoop()
	{
		stop_.store(true);
		thread_.join();
	}
	FrameLoop(const FrameLoop&) = delete;
	FrameLoop& operator=(const FrameLoop&) = delete;
private:
	std::atomic<bool> stop_{false};
	std::thread thread_;
};
} // namespace

TEST_CASE("Overlay metrics JSON lists every series", "[unit][ci][overlay]")
{
	ovl::OverlayMetricsView view{.appliedControlRecords = 2, .renderedGeneration = 4, .renderedPresentSerial = 17};
	view.seriesCounters.unknownPoints = 3;
	view.series.push_back(ovl::SeriesStatsEntry{.seriesId = 1,
												.token = "fps",
												.use = ui::SeriesUse::Readout,
												.stats = ui::SeriesBufferStats{.capacity = 1,
																			   .size = 1,
																			   .generation = 2,
																			   .firstNs = 10,
																			   .lastNs = 20,
																			   .newest = 60.5,
																			   .min = 59.0,
																			   .max = 60.5}});
	view.series.push_back(ovl::SeriesStatsEntry{.seriesId = 2, .token = "gpu_util", .use = ui::SeriesUse::Graph});
	const json metrics = json::parse(ovl::FormatOverlayMetricsJson(view));
	CHECK(metrics["schema"] == "pmon.overlay_metrics");
	CHECK(metrics["schema_version"] == 2);
	CHECK(metrics["rendered_generation"] == 4);
	CHECK(metrics["rendered_present_serial"] == 17);
	CHECK(metrics["series_counters"]["unknown_points"] == 3);
	REQUIRE(metrics["series"].size() == 2);
	const json& fps = metrics["series"][0];
	CHECK(fps["token"] == "fps");
	CHECK(fps["role"] == "readout");
	CHECK(fps["newest"] == 60.5);
	CHECK(fps["min"] == 59.0);
	CHECK(fps["size"] == 1);
	CHECK(metrics["series"][1]["role"] == "graph");
	CHECK(metrics["series"][1]["newest"].is_null());
}

TEST_CASE("Snapshot inspection returns correlated overlay UI and metrics", "[unit][ci][overlay][inspection]")
{
	InspectionRecorder recorder;
	ifr::Framework runtime(ConfigFor_(recorder.reactor.SocketSpec()));
	ovl::OverlaySession session(runtime.Services());
	recorder.overlay.SetPresenterPid((uint32_t)getpid());
	const FrameLoop loop(runtime, session);
	REQUIRE(WaitFor([&] { return session.Snapshot().generation == 0 && session.Metrics().renderedPresentSerial > 0; }));

	SECTION("an armed present answers with the UI tree and metrics of the frame drawn for it")
	{
		const uint32_t pid = (uint32_t)getpid();
		REQUIRE(WaitFor([&] { return recorder.inspection.GetConnectedPids() == std::vector<uint32_t>{pid}; }));
		const insp::InspectionResult inspected = recorder.inspection.Inspect(
			pid, (uint32_t)ipc::InspectSection::UiTree | (uint32_t)ipc::InspectSection::Metrics,
			std::filesystem::temp_directory_path(), chro::milliseconds(3000));
		REQUIRE(inspected.armed);
		CHECK(inspected.surface == 3);
		CHECK(inspected.generation == 0);
		REQUIRE(inspected.sections.size() == 2);
		REQUIRE(inspected.sections[0].ok);
		const json tree = json::parse(inspected.sections[0].body);
		CHECK(tree["schema"] == "pmon.ui_tree");
		CHECK(tree["surface_id"] == 3);
		CHECK(tree["present_serial"] == inspected.serial);
		CHECK_FALSE(tree["nodes"].empty());
		REQUIRE(inspected.sections[1].ok);
		const json metrics = json::parse(inspected.sections[1].body);
		CHECK(metrics["schema"] == "pmon.overlay_metrics");
		CHECK(metrics["rendered_present_serial"] == inspected.serial);
	}
}

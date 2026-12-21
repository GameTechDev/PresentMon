// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionWorkload.h"
#include "MeasurementBootstrap.h"
#include "MeasurementIpcTestHelpers.h"
#include "SessionControlWaiter.h"

#include <Session/CaptureSessionConfig.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace cap = pmon::lin::ses::cap;
namespace ipc = pmon::lin::ipc;
namespace present = pmon::lin::msr::present;
namespace ses = pmon::lin::ses;
using Level = pmon::lin::util::log::Level;

namespace {
/// Reports `count` records lost by the runtime of process 4242, as a Dropped record would.
void ReportLayerDrops_(ses::SessionIpcListener& listener, const uint64_t count)
{
	listener.Frame().OnDropped(pmon::lin::test::FrameConnection(4242),
						   ipc::DroppedReport{.messageType = present::kPresentObserved, .count = count});
}
} // namespace

TEST_CASE("workload IPC interval counts loss outside recorded segments exactly once",
		  "[unit][ci][session][segment_ipc]")
{
	ses::SessionIpcListener listener(false);
	ses::MeasurementBootstrap bootstrap;
	const ses::SessionLoadout plan = bootstrap.BuildDefaultLoadout(true, false);
	const ses::CaptureSessionConfig config{};
	cap::SessionControlWaiter control;
	ses::CaptureSessionWorkload workload(listener, plan, config, control);

	// Loss during warmup or before lock-on, before any segment has been recorded.
	ReportLayerDrops_(listener, 3);
	const ses::SegmentIpcEvent first = workload.CloseIpcInterval(0, 10, 1.0);
	CHECK(first.level == Level::Warn);
	CHECK(first.fields.JsonBody().find(R"("layer_reported_drops":3)") != std::string::npos);

	// The interval is consumed: an immediately following segment sees nothing.
	const ses::SegmentIpcEvent second = workload.CloseIpcInterval(1, 10, 1.0);
	CHECK(second.level == Level::Info);
	CHECK(second.fields.JsonBody().find(R"("layer_reported_drops":0)") != std::string::npos);

	// Loss in the idle gap between two toggled segments lands in the next segment.
	ReportLayerDrops_(listener, 2);
	const ses::SegmentIpcEvent third = workload.CloseIpcInterval(2, 10, 1.0);
	CHECK(third.level == Level::Warn);
	CHECK(third.fields.JsonBody().find(R"("layer_reported_drops":2)") != std::string::npos);
}

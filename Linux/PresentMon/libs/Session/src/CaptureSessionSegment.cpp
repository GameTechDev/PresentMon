// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionSegment.h"
#include "CaptureSessionWorkload.h"
#include "SegmentIpcEvent.h"
#include "StaticExportSeeding.h"

#include <Reporting/CaptureSegmentFrameOutput.h>
#include <Reporting/FrameCsvWriter.h>
#include <Reporting/CaptureSegmentSummaryOutput.h>
#include "SessionCaptureNaming.h"
#include <Session/SessionCaptureOutputs.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/RecorderLogEvent.h>

#include <spdlog/spdlog.h>

#include <optional>
#include <string>
#include <utility>

namespace fs = std::filesystem;
namespace pmon::lin::ses {
using namespace util;
namespace msr = pmon::lin::msr;
namespace rpt = pmon::lin::rpt;

void CaptureSessionSegment::BindStreamCatalog(
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId,
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> streamIdToAggregationBinding,
	std::unordered_map<std::uint32_t, msr::StreamValueFormat> streamIdToValueFormat)
{
	frameCollector_.SetStreamIdToCatalogId(streamIdToCatalogId);
	frameCollector_.SetStreamAggregationBindings(streamIdToAggregationBinding);
	summaryAccumulator_.SetStreamIdToCatalogId(streamIdToCatalogId);
	summaryAccumulator_.SetStreamAggregationBindings(std::move(streamIdToAggregationBinding));
	summaryAccumulator_.SetStreamIdToValueFormat(std::move(streamIdToValueFormat));
}

void CaptureSessionSegment::MergeStaticExportSeeds(
	const std::unordered_map<msr::StreamId, msr::StreamPayload>& staticValues)
{
	frameCollector_.MergeStaticHoldLastValues(staticValues);
}

void CaptureSessionSegment::BeginRecording(CaptureSessionWorkload& workload)
{
	recordingStartNs_ = 0;
	frameCollector_.ClearFrameRecordingState();
	summaryAccumulator_.Clear();
	RefreshStaticExportSeeds(workload, *this, false);
	// Enable both consumers while present ingest is paused, so no present is partly emitted when recording starts.
	workload.WithPresentIngestPaused([this] {
		frameCollector_.SetFrameRecordingEnabled(true);
		summaryAccumulator_.SetRecordingEnabled(true);
	});
}

void CaptureSessionSegment::EndRecording(CaptureSessionWorkload& workload)
{
	workload.WithPresentIngestPaused([this] {
		frameCollector_.SetFrameRecordingEnabled(false);
		summaryAccumulator_.SetRecordingEnabled(false);
	});
}

bool CaptureSessionSegment::RecordingEnabled() const { return frameCollector_.FrameRecordingEnabled(); }

namespace {
[[nodiscard]] SteamCaptureNamingInput SteamNamingInputFromWorkload_(const CaptureSessionWorkload& workload)
{
	SteamCaptureNamingInput input{};
	if (const std::optional<LockedWorkloadIdentity>& snapshot = workload.LockedWorkloadIdentitySnapshot()) {
		input.steamAppName = snapshot->steamAppName;
	}
	if (input.steamAppName.empty()) {
		if (const auto nameValue = workload.QueryStaticStream("#steam_app_name", std::nullopt)) {
			if (const auto* name = std::get_if<std::string>(&*nameValue)) {
				input.steamAppName = *name;
			}
		}
	}
	return input;
}
} // namespace

std::size_t CaptureSessionSegment::FinalizeAndWrite(CaptureSessionWorkload& workload,
													const CaptureSessionConfig& config, const int64_t segmentStartNs,
													const int64_t endNs, const std::optional<unsigned> segmentIndex)
{
	const double wallSeconds = (double)(endNs - segmentStartNs) / 1e9;
	EndRecording(workload);
	std::vector<agg::FrameRecord> frameRecords = frameCollector_.Records();
	const std::size_t presentsCollected = frameRecords.size();
	summaryAccumulator_.SetSessionWallSeconds(wallSeconds);

	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = (std::uint64_t)segmentStartNs;
	framePackage.frameRecords = std::move(frameRecords);
	framePackage.allFrameCsvColumns = config.outputOptions.allFrameCsvColumns;
	framePackage.keepFirstFrame = config.outputOptions.keepFirstFrame;
	for (const SessionLoadout::FrameExportColumn& column : workload.FrameExportColumns()) {
		framePackage.frameExportCatalog.push_back(column.leaf);
	}

	// The summary frame count is the CSV row count, so the two always agree (the CSV omits rows with no interval).
	summaryAccumulator_.SetCompletedFrameCount(rpt::CountFrameCsvRows(framePackage));
	agg::SegmentSummary summary = summaryAccumulator_.BuildSummary();
	summary.context.segmentStartNs = framePackage.sessionStartNs;
	summary.context.segmentWallSeconds = wallSeconds;

	fs::path outBase = config.outNameBase;
	if (config.IsSupervisorMultiWorkload()) {
		const SteamCaptureNamingInput naming = SteamNamingInputFromWorkload_(workload);
		const std::string timestamp = FormatCaptureTimestampYmdHms();
		outBase = ResolveSteamCaptureOutputBase(config.outNameBase, naming, timestamp);
	}

	const rpt::CaptureSegmentFrameOutputOptions frameOpts{.outNameBase = outBase, .segmentIndex = segmentIndex};
	rpt::WriteCaptureSegmentFrameCsv(framePackage, frameOpts);

	const rpt::CaptureSegmentSummaryOutputOptions summaryOpts{
		.outNameBase = outBase, .segmentIndex = segmentIndex, .writeSummaryFile = config.outputOptions.writeSummary};
	rpt::WriteCaptureSegmentSummary(summary, summaryOpts);

	const std::size_t frameCount = agg::PresentFrameCount(summary);
	// The IPC interval is owned by the workload (not this segment) so traffic before and between segments is
	// reported by the next segment instead of being lost.
	const SegmentIpcEvent ipcEvent = workload.CloseIpcInterval(segmentIndex, frameCount, wallSeconds);
	diag::LogEvent(ipcEvent.level, diag::kSegmentIpc, ipcEvent.fields,
				   "capture segment IPC summary: frames={} session_s={:.3f}", frameCount, wallSeconds);
	if (segmentIndex) {
		spdlog::info("capture segment {} written: frames={} session_s={:.3f}", *segmentIndex, frameCount, wallSeconds);
	} else {
		spdlog::info("capture segment workload written: frames={} session_s={:.3f}", frameCount, wallSeconds);
	}
	return presentsCollected;
}
} // namespace pmon::lin::ses

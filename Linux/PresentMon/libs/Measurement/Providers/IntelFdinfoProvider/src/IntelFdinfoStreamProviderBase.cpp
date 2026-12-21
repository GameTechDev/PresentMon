// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelFdinfoStreamProviderBase.h"
#include "StreamFormatPresets.h"

#include "IntelDrmRenderDiscover.h"
#include "MeasurementInternalIds.h"
#include <unistd.h>

namespace pmon::lin::msr::intel_fdinfo {
namespace msr = pmon::lin::msr;
namespace {
using pmon::lin::pcom::DiscoverIntelFdinfoPathsForDriver;
using pmon::lin::pcom::DiscoverIntelRenderNodesForDriver;
using pmon::lin::pcom::ShouldRediscoverIntelFdinfoPaths;
} // namespace

IntelFdinfoStreamProviderBase::IntelFdinfoStreamProviderBase(PollScheduler& pollScheduler, std::string driverName,
															 std::string_view providerNamespace)
	: StreamProviderBase(pollScheduler)
	, driverName_(std::move(driverName))
	, providerNamespace_(providerNamespace)
{}

int IntelFdinfoStreamProviderBase::ProbePid_(const WorkloadPid workloadPid)
{
	if (workloadPid) {
		return workloadPid.value;
	}
	return static_cast<int>(getpid());
}

std::vector<ProviderDeviceCatalog> IntelFdinfoStreamProviderBase::DiscoverStreamsByDevice(WorkloadPid)
{
	std::vector<ProviderDeviceCatalog> devices;
	fdinfoPaths_.clear();
	bdfByDeviceId_.clear();

	const auto renderNodes = DiscoverIntelRenderNodesForDriver(driverName_);

	ProviderDeviceId nextDeviceId{1};
	for (const auto& node : renderNodes) {
		const ProviderDeviceId deviceId = nextDeviceId;
		nextDeviceId = ProviderDeviceId{nextDeviceId.value + 1};
		bdfByDeviceId_[deviceId] = node.pciBdf;

		// Render node presence declares capability; workload fdinfo supplies counters after presenter lock.
		const bool adapterPresent = !node.pciBdf.empty();
		const bool utilAvailable = adapterPresent;
		const bool vramAvailable = adapterPresent;

		ProviderDeviceCatalog device{};
		device.deviceId = deviceId;
		device.fingerprint = DeviceFingerprint::GraphicsAdapter(node.pciBdf);
		device.streams = {
			{.catalogId = "#gpu_util_percent",
			 .csvColumnName = "GPUUtilization",
			 .exportOrdinal = 1200,
			 .priority = 20,
			 .streamBinding = StreamBindingRequirement::Both,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = utilAvailable,
			 .valueFormat = ::pmon::lin::pcom::fmt::kPercentFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry,
			 .aggregationBinding = aggb::kSegmentHold},
			{.catalogId = "#vram_used_bytes",
			 .csvColumnName = "GPUMemUsed",
			 .exportOrdinal = 1400,
			 .priority = 20,
			 .streamBinding = StreamBindingRequirement::Both,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = vramAvailable,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportInteger,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
		};
		devices.push_back(std::move(device));
	}
	return devices;
}

void IntelFdinfoStreamProviderBase::ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink,
														  WorkloadPid workloadPid, std::optional<uint64_t> pollPeriodNs)
{
	if (pendingFdinfoDiscoverOnActivate_) {
		pendingFdinfoDiscoverOnActivate_ = false;
		const int probePid = ProbePid_(workloadPid);
		if (probePid > 0) {
			const uint64_t nowNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
															 std::chrono::steady_clock::now().time_since_epoch())
															 .count());
			RediscoverFdinfoPathsForWorkload_(nowNs, probePid);
		}
	}
	gatherSession_.SetPaths(fdinfoPaths_);
	StreamProviderBase::ActivateStreamBinding(binding, sink, workloadPid, pollPeriodNs);
}

void IntelFdinfoStreamProviderBase::DeactivateAllBindings()
{
	gatherSession_.Close();
	lastGatherNs_ = 0;
	lastGatherResult_.clear();
	pendingFdinfoDiscoverOnActivate_ = true;
	StreamProviderBase::DeactivateAllBindings();
}

void IntelFdinfoStreamProviderBase::OnBoundWorkloadPidChanged(WorkloadPid workloadPid)
{
	fdinfoPaths_.clear();
	lastGatherNs_ = 0;
	lastFdinfoDiscoverNs_ = 0;
	lastGatherResult_.clear();
	gatherSession_.Close();
	pendingFdinfoDiscoverOnActivate_ = false;
	if (workloadPid) {
		const uint64_t nowNs = static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
				.count());
		RediscoverFdinfoPathsForWorkload_(nowNs, workloadPid.value);
		gatherSession_.SetPaths(fdinfoPaths_);
	}
}

void IntelFdinfoStreamProviderBase::MaybeRefreshFdinfoPaths_(const uint64_t nowNs)
{
	const WorkloadPid workloadPid = BoundWorkloadPid();
	if (!workloadPid || workloadPid.value <= 0) {
		return;
	}
	if (!ShouldRediscoverIntelFdinfoPaths(nowNs, lastFdinfoDiscoverNs_)) {
		return;
	}
	lastFdinfoDiscoverNs_ = nowNs;
	const auto discovered = DiscoverIntelFdinfoPathsForDriver(workloadPid.value, "/proc", driverName_);
	if (discovered == fdinfoPaths_) {
		return;
	}
	fdinfoPaths_ = discovered;
	gatherSession_.SetPaths(fdinfoPaths_);
}

void IntelFdinfoStreamProviderBase::RediscoverFdinfoPathsForWorkload_(const uint64_t nowNs, const int workloadPid)
{
	if (workloadPid <= 0) {
		return;
	}
	lastFdinfoDiscoverNs_ = nowNs;
	fdinfoPaths_ = DiscoverIntelFdinfoPathsForDriver(workloadPid, "/proc", driverName_);
}

const std::map<std::string, pmon::lin::pcom::IntelFdinfoGpuState>& IntelFdinfoStreamProviderBase::GpusForPollWake_(
	uint64_t nowNs)
{
	MaybeRefreshFdinfoPaths_(nowNs);
	if (lastGatherNs_ != nowNs) {
		lastGatherNs_ = nowNs;
		lastGatherResult_ = gatherSession_.Gather();
	}
	return lastGatherResult_;
}

PollBootstrapKind IntelFdinfoStreamProviderBase::PollBootstrapKindForBinding_(
	const ResolvedStreamBinding& binding) const
{
	if (binding.catalogId == "#gpu_util_percent") {
		return PollBootstrapKind::DeltaFastPollSequence;
	}
	if (binding.catalogId == "#vram_used_bytes") {
		return PollBootstrapKind::ImmediateSample;
	}
	return PollBootstrapKind::None;
}

void IntelFdinfoStreamProviderBase::OnPollStream_(StreamId streamId, uint64_t nowNs)
{
	MaybeRefreshFdinfoPaths_(nowNs);
	const auto* binding = FindBinding(streamId);
	if (binding == nullptr || !binding->providerDeviceId || fdinfoPaths_.empty()) {
		return;
	}
	const auto bdfIt = bdfByDeviceId_.find(*binding->providerDeviceId);
	if (bdfIt == bdfByDeviceId_.end()) {
		return;
	}
	const auto& gpus = GpusForPollWake_(nowNs);
	const std::string& bdf = bdfIt->second;
	const auto gpuIt = gpus.find(bdf);
	if (gpuIt == gpus.end()) {
		return;
	}
	const auto& gpu = gpuIt->second;
	if (binding->catalogId == "#gpu_util_percent") {
		PollGpuUtilForBdf_(*binding, bdf, gpu, nowNs);
	} else if (binding->catalogId == "#vram_used_bytes" && gpu.vramBytes > 0) {
		EmitMeasurement(binding->streamId, TimestampNs{nowNs},
						msr::EncodeByteCountForFormat(static_cast<double>(gpu.vramBytes),
													  ::pmon::lin::pcom::fmt::kBytesExportInteger));
	}
}
} // namespace pmon::lin::msr::intel_fdinfo

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "MeasurementBootstrap.h"

#include <Session/SessionActivation.h>
#include <Session/SessionRun.h>

#include <Measurement/StreamCoordinator.h>
#include <spdlog/spdlog.h>

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;
namespace vkp = pmon::lin::vkp;

MeasurementBootstrap::MeasurementBootstrap()
{
	captureHost_.StartIpc();
	coordinator_ = msr::StreamCoordinator::CreateWithCoreProviders(&captureHost_);
}

MeasurementBootstrap::~MeasurementBootstrap() = default;

msr::StreamCatalog MeasurementBootstrap::GetCatalog() const { return coordinator_->GetStreamCatalog(); }

SessionLoadout MeasurementBootstrap::BuildDefaultLoadout(const bool includePresentMetrics,
														 const bool allFrameCsvColumns) const
{
	const msr::StreamCatalog catalog = coordinator_->GetStreamCatalog();
	const std::vector<SessionLoadout::Entry> templateLoadout = DefaultSessionLoadout(catalog, includePresentMetrics);
	const std::optional<msr::LogicalDeviceId> sessionGpu = PickSessionGpu(templateLoadout, catalog);
	if (sessionGpu) {
		spdlog::info("measurement bootstrap: GPU telemetry scoped to logical device {}", sessionGpu->value);
	}
	SessionLoadout plan{
		.loadout = ApplySessionGpuToLoadout(templateLoadout, catalog, sessionGpu),
		.frameExportColumns = {},
		.sessionGpuId = sessionGpu,
		.includePresentMetrics = includePresentMetrics,
	};
	plan.frameExportColumns =
		BuildFrameExportColumns(catalog, plan.loadout, sessionGpu, *coordinator_, allFrameCsvColumns);
	return plan;
}

std::string MeasurementBootstrap::ResolveLayerDirectory(const CaptureSessionConfig& config)
{
	std::string layerDir = config.runOptions.layerPath.value_or(ResolveDefaultLayerDirectory());
	if (layerDir.empty()) {
		return {};
	}
	layerDir = ResolveAbsoluteDirectory(layerDir);
	return layerDir;
}

std::vector<std::string> MeasurementBootstrap::BuildLayerEnviron(
	const std::string_view layerDir, const std::optional<ChildLayerLogOptions>& layerLog) const
{
	const vkp::VulkanLayerLogEnviron* logPtr = nullptr;
	vkp::VulkanLayerLogEnviron logEnviron{};
	if (layerLog) {
		logEnviron.destination = layerLog->destination;
		logEnviron.level = layerLog->level;
		logPtr = &logEnviron;
	}
	return captureHost_.BuildLayerEnvironExtra(layerDir, logPtr);
}
} // namespace pmon::lin::ses

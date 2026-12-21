// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "MeasurementBootstrap.h"

#include <Session/SessionActivation.h>

#include <Measurement/StreamCoordinator.h>
#include <spdlog/spdlog.h>

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;

MeasurementBootstrap::MeasurementBootstrap() { coordinator_ = msr::StreamCoordinator::CreateWithCoreProviders(); }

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
} // namespace pmon::lin::ses

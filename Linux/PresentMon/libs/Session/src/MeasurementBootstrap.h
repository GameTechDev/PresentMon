// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/CaptureSessionConfig.h>
#include <Session/SessionLoadout.h>
#include <Session/SessionRun.h>
#include <VulkanLayerHost/VulkanCaptureHost.h>

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::ses {
/// Short-lived Vulkan IPC + coordinator used to query catalog and plan loadout before capture.
class MeasurementBootstrap
{
public:
	MeasurementBootstrap();
	~MeasurementBootstrap();

	[[nodiscard]] pmon::lin::msr::StreamCatalog GetCatalog() const;
	[[nodiscard]] SessionLoadout BuildDefaultLoadout(bool includePresentMetrics, bool allFrameCsvColumns = false) const;
	[[nodiscard]] static std::string ResolveLayerDirectory(const CaptureSessionConfig& config);
	[[nodiscard]] std::vector<std::string> BuildLayerEnviron(std::string_view layerDir,
															 const std::optional<ChildLayerLogOptions>& layerLog) const;

	MeasurementBootstrap(const MeasurementBootstrap&) = delete;
	MeasurementBootstrap& operator=(const MeasurementBootstrap&) = delete;
	MeasurementBootstrap(MeasurementBootstrap&&) noexcept = delete;
	MeasurementBootstrap& operator=(MeasurementBootstrap&&) noexcept = delete;
private:
	pmon::lin::vkp::VulkanCaptureHost captureHost_;
	std::unique_ptr<pmon::lin::msr::StreamCoordinator> coordinator_;
};
} // namespace pmon::lin::ses

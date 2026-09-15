// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "StreamProviderBase.h"
#include <Measurement/StreamEvent.h>
#include <VulkanLayerHost/VulkanCaptureHost.h>
#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <optional>
#include <string_view>

namespace pmon::lin::msr::vulkan {
/// Vulkan present stream provider: catalog, static workload pid, present event ingest.
class VulkanPresentHostProvider final : public StreamProviderBase
{
public:
	VulkanPresentHostProvider();
	~VulkanPresentHostProvider() override;

	[[nodiscard]] std::string_view ProviderNamespace() const override;
	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override;

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																	WorkloadPid) override;

	void BindCaptureHost(vkp::VulkanCaptureHost* captureHost);
private:
	void IngestPresent_(const vkp::VulkanCaptureIpcMessage& message);

	vkp::VulkanCaptureHost* captureHost_ = nullptr;
};
} // namespace pmon::lin::msr::vulkan

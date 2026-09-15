// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerHost/VulkanEventTransport.h>

#include <VulkanLayerHost/VulkanCaptureHost.h>
#include <VulkanLayerHost/VulkanCaptureIpc.h>
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>

namespace pmon::lin::test {
struct CoreCoordinatorFixture
{
	vkp::VulkanCaptureHost captureHost;
	std::unique_ptr<pmon::lin::msr::StreamCoordinator> coordinator;

	CoreCoordinatorFixture()
	{
		captureHost.StartIpc();
		coordinator = pmon::lin::msr::StreamCoordinator::CreateWithCoreProviders(&captureHost);
	}

	[[nodiscard]] std::string PresenterSocketSpec() const { return std::string(captureHost.SocketSpec()); }
};

inline void SendTargetActivationIpc(const std::string& socketSpec, const int workloadPid)
{
	const auto clientFd = pmon::lin::vkp::ConnectAbstractVulkanEventSocket(socketSpec);
	REQUIRE(clientFd.has_value());
	const pmon::lin::vkp::VulkanCaptureIpcMessage message =
		pmon::lin::vkp::MakeCaptureIpcTargetActivationMessage(static_cast<uint32_t>(workloadPid), 0);
	REQUIRE(send(*clientFd, &message, sizeof(message), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(message)));
	close(*clientFd);
}

inline void WaitForRegistryResolved(pmon::lin::msr::StreamCoordinator& coordinator)
{
	(void)coordinator.GetStreamCatalog();
}

struct CatalogLeafLocation
{
	std::optional<pmon::lin::msr::LogicalDeviceId> logicalDeviceId;
	pmon::lin::msr::CatalogStreamEntry entry;
};

inline std::optional<CatalogLeafLocation> FindCatalogLeaf(
	const pmon::lin::msr::StreamCatalog& catalog, const std::string_view catalogId,
	const std::optional<pmon::lin::msr::LogicalDeviceId> device = std::nullopt)
{
	if (device) {
		for (const pmon::lin::msr::DeviceStreamCatalog& section : catalog.devices) {
			if (section.device.id != *device) {
				continue;
			}
			for (const pmon::lin::msr::CatalogStreamEntry& leaf : section.streams) {
				if (leaf.catalogId == catalogId) {
					return CatalogLeafLocation{section.device.id, leaf};
				}
			}
		}
		return std::nullopt;
	}
	for (const pmon::lin::msr::CatalogStreamEntry& leaf : catalog.global) {
		if (leaf.catalogId == catalogId) {
			return CatalogLeafLocation{std::nullopt, leaf};
		}
	}
	for (const pmon::lin::msr::DeviceStreamCatalog& section : catalog.devices) {
		for (const pmon::lin::msr::CatalogStreamEntry& leaf : section.streams) {
			if (leaf.catalogId == catalogId) {
				return CatalogLeafLocation{section.device.id, leaf};
			}
		}
	}
	return std::nullopt;
}

inline std::optional<CatalogLeafLocation> FindCatalogLeaf(
	const pmon::lin::msr::StreamCoordinator& coordinator, const std::string_view catalogId,
	const std::optional<pmon::lin::msr::LogicalDeviceId> device = std::nullopt)
{
	return FindCatalogLeaf(coordinator.GetStreamCatalog(), catalogId, device);
}
} // namespace pmon::lin::test

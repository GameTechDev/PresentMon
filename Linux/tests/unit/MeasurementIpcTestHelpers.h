// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/Present/FrameChannelHandler.h>
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <cstdint>

namespace pmon::lin::test {
/// Core-provider coordinator fed by a Frame channel handler (records are injected without a socket).
struct CoreCoordinatorFixture
{
	pmon::lin::msr::present::FrameChannelHandler frame{0};
	std::unique_ptr<pmon::lin::msr::StreamCoordinator> coordinator;

	CoreCoordinatorFixture() { coordinator = pmon::lin::msr::StreamCoordinator::CreateWithCoreProviders(&frame); }
};

/// Frame connection identity of a Vulkan runtime in process `pid`.
inline pmon::lin::ipc::ConnectionInfo FrameConnection(const int pid)
{
	return pmon::lin::ipc::ConnectionInfo{
		.connectionId = (uint64_t)pid,
		.channel = pmon::lin::ipc::ChannelKind::Frame,
		.api = pmon::lin::ipc::GraphicsApi::Vulkan,
		.pid = (uint32_t)pid,
		.peerPid = (uint32_t)pid,
	};
}

/// Delivers a ContextObserved from process `pid` (locks the presenter in direct mode).
inline void ObserveContext(pmon::lin::msr::present::FrameChannelHandler& frame, const int pid)
{
	frame.HandleContextObserved(FrameConnection(pid), pmon::lin::msr::present::ContextObserved{.contextId = 1});
}

/// Delivers a successful PresentObserved from process `pid` lasting 16.67 ms from `presentStartMs`.
inline void ObservePresent(pmon::lin::msr::present::FrameChannelHandler& frame, const int pid,
						   const double presentStartMs, const uint64_t swapchainHandle = 0x1000)
{
	const double presentEndMs = presentStartMs + (16.0 + 2.0 / 3.0);
	frame.HandlePresentObserved(FrameConnection(pid), pmon::lin::msr::present::PresentObserved{
															 .surfaceId = swapchainHandle,
															 .startNs = (int64_t)(presentStartMs * 1e6),
															 .endNs = (int64_t)(presentEndMs * 1e6),
															 .swapchainHandle = swapchainHandle,
														 });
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

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DeviceFingerprint.h"
#include "IStreamProvider.h"
#include "IntelDrmMemoryQuery.h"
#include "IntelDrmRenderDiscover.h"
#include <Measurement/StreamCatalog.h>
#include "ProviderFactoryRegistry.h"
#include "StreamFormatPresets.h"
#include "StreamPollPresets.h"

#include <spdlog/spdlog.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pmon::lin::msr::intel_drm_memory {
namespace {
/// Tracks discovery health so expected absence and post-success breakage use different severity.
struct DrmMemoryQueryLogState
{
	/// True after this adapter has returned a valid total at least once.
	bool everSucceeded = false;
	/// Suppresses repeated initial-discovery diagnostics for the same adapter.
	bool initialFailureLogged = false;
	/// Suppresses repeated errors while a previously healthy adapter remains broken.
	bool brokenFailureLogged = false;
};

/// Static total VRAM from the i915 and Xe DRM memory-region query UAPIs.
class IntelDrmMemoryStreamProvider final : public IStreamProvider
{
public:
	/// Identifies this provider in coordinator diagnostics.
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "pmon_intel_drm_memory"; }

	/// Discovers Intel render nodes and exposes total device-local memory when the driver query succeeds.
	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override
	{
		totalBytesByDevice_.clear();
		std::vector<ProviderDeviceCatalog> catalogs;
		ProviderDeviceId nextDeviceId{1};
		const std::array<std::string, 2> driverNames{"i915", "xe"};
		for (const std::string& driverName : driverNames) {
			const std::vector<pcom::IntelRenderNode> nodes = pcom::DiscoverIntelRenderNodesForDriver(driverName);
			if (nodes.empty()) {
				if (missingDriverLogged_.insert(driverName).second) {
					if (driverEverSucceeded_.contains(driverName)) {
						spdlog::error("intel_drm_memory: {} render nodes disappeared after a successful query",
									  driverName);
					} else {
						spdlog::debug("intel_drm_memory: no {} render nodes discovered", driverName);
					}
				}
				continue;
			}
			missingDriverLogged_.erase(driverName);

			for (const pcom::IntelRenderNode& node : nodes) {
				const ProviderDeviceId deviceId = nextDeviceId;
				nextDeviceId = ProviderDeviceId{nextDeviceId.value + 1};
				std::optional<std::uint64_t> totalBytes;
				DrmMemoryQueryLogState& logState = queryLogStateByPciBdf_[node.pciBdf];
				try {
					totalBytes = pcom::QueryIntelDrmDeviceMemoryBytes(node.renderName, driverName);
					if (logState.brokenFailureLogged) {
						spdlog::debug("intel_drm_memory: {} query recovered for {} ({})", driverName, node.pciBdf,
									  node.renderName);
					}
					logState.everSucceeded = true;
					logState.brokenFailureLogged = false;
					driverEverSucceeded_.insert(driverName);
					spdlog::debug("intel_drm_memory: {} reported {} device-memory bytes for {} ({})", driverName,
								  *totalBytes, node.pciBdf, node.renderName);
				} catch (const pcom::IntelDrmMemoryQueryError& error) {
					if (logState.everSucceeded) {
						if (!logState.brokenFailureLogged) {
							logState.brokenFailureLogged = true;
							spdlog::error("intel_drm_memory: query failed after prior success for {} ({}, {}): {}",
										  node.pciBdf, driverName, node.renderName, error.what());
						}
					} else if (!logState.initialFailureLogged) {
						logState.initialFailureLogged = true;
						const pcom::IntelDrmMemoryQueryFailureKind kind = error.GetKind();
						if (kind == pcom::IntelDrmMemoryQueryFailureKind::InvalidResponse ||
							kind == pcom::IntelDrmMemoryQueryFailureKind::Overflow ||
							kind == pcom::IntelDrmMemoryQueryFailureKind::UnsupportedDriver) {
							spdlog::warn("intel_drm_memory: initial query returned an invalid result for {} ({}, "
										 "fallback may be used): {}",
										 node.pciBdf, node.renderName, error.what());
						} else {
							spdlog::debug("intel_drm_memory: source unavailable for {} ({}, {}, fallback may be "
										  "used): {}",
										  node.pciBdf, driverName, node.renderName, error.what());
						}
					}
				}
				if (totalBytes) {
					totalBytesByDevice_.emplace(deviceId, *totalBytes);
					staticCacheMissLogged_.erase(deviceId.value);
				}

				ProviderDeviceCatalog gpu{};
				gpu.deviceId = deviceId;
				gpu.fingerprint = DeviceFingerprint::GraphicsAdapter(node.pciBdf);
				gpu.streams = {
					{.catalogId = "#gpu_vram_total_bytes",
					 .csvColumnName = "GPUMemTotalSize",
					 .exportOrdinal = 1450,
					 .priority = 20,
					 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
					 .delivery = StreamDelivery::Static,
					 .inputCatalogIds = {},
					 .available = totalBytes.has_value(),
					 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportInteger,
					 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
				};
				catalogs.push_back(std::move(gpu));
			}
		}
		return catalogs;
	}

	/// Static streams require no scheduler activation.
	void ActivateStreamBinding(const ResolvedStreamBinding&, IEventSink&, WorkloadPid, std::optional<uint64_t>) override
	{}

	/// This provider owns no active polling state.
	void DeactivateAllBindings() override {}

	/// Returns the device-local byte count cached during discovery.
	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																 WorkloadPid) override
	{
		if (!binding.providerDeviceId || binding.catalogId != "#gpu_vram_total_bytes") {
			return std::nullopt;
		}
		const auto it = totalBytesByDevice_.find(*binding.providerDeviceId);
		if (it == totalBytesByDevice_.end()) {
			if (staticCacheMissLogged_.insert(binding.providerDeviceId->value).second) {
				spdlog::error("intel_drm_memory: resolved static stream {} has no cached value for provider device {}",
							  binding.catalogId, binding.providerDeviceId->value);
			}
			return std::nullopt;
		}
		return it->second;
	}
private:
	/// Total device-local bytes keyed by provider-local device ID.
	std::map<ProviderDeviceId, std::uint64_t> totalBytesByDevice_;
	/// Discovery log state keyed by stable PCI BDF across repeated discovery calls.
	std::map<std::string, DrmMemoryQueryLogState> queryLogStateByPciBdf_;
	/// Driver families already reported as absent during discovery.
	std::set<std::string> missingDriverLogged_;
	/// Driver families that produced at least one successful query on this provider instance.
	std::set<std::string> driverEverSucceeded_;
	/// Provider device IDs whose unexpected static-cache miss has already been logged.
	std::set<std::uint32_t> staticCacheMissLogged_;
};
} // namespace

namespace {
const bool kRegisterIntelDrmMemoryProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler&) { return std::make_unique<IntelDrmMemoryStreamProvider>(); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::intel_drm_memory

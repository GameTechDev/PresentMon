// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/FrameClaim.h>
#include <Measurement/StreamEvent.h>
#include <Measurement/StreamCoordinator.h>
#include <Measurement/IEventSink.h>
#include "CatalogAvailabilityResolver.h"
#include "CoordinatorRouterSink.h"
#include "DeviceFingerprint.h"
#include "IStreamProvider.h"
#include "StreamRegistry.h"
#include "PollScheduler.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::msr {
class IPresentSource;
namespace present {
class PresentRecorderProvider;
}

/// Internal coordinator state: provider registry, resolve, activation, and event routing.
struct StreamCoordinatorImpl
{
	~StreamCoordinatorImpl();

	/// One active catalog subscription owned for the coordinator lifetime.
	struct SubscriptionRecord_
	{
		IEventSink& sink;
		StreamId streamId{};
		std::string catalogId;
		std::optional<LogicalDeviceId> logicalDeviceId;
		std::optional<uint64_t> pollPeriodNs;
	};
	/// One registered provider plus resolved and currently active bindings.
	struct ProviderInstance_
	{
		/// Owned provider implementation.
		std::unique_ptr<IStreamProvider> provider;
		/// All bindings assigned to this provider after resolve (may be inactive).
		std::vector<ResolvedStreamBinding> bindings;
		/// Bindings activated in the current reconcile pass.
		std::vector<ResolvedStreamBinding> activeBindings;
	};

	/// Subscription/activation scope: logical device + catalog id (device-less when id is unset).
	struct OverlapKey_
	{
		/// GPU scope when the binding is adapter-scoped; unset for device-less catalog rows.
		std::optional<LogicalDeviceId> logicalDeviceId;
		/// Canonical catalog id for activation overlap checks.
		std::string catalogId;
	};

	struct OverlapKeyLess_
	{
		bool operator()(const OverlapKey_& a, const OverlapKey_& b) const
		{
			if (a.logicalDeviceId.has_value() != b.logicalDeviceId.has_value()) {
				return a.logicalDeviceId.has_value() < b.logicalDeviceId.has_value();
			}
			if (a.logicalDeviceId && b.logicalDeviceId && *a.logicalDeviceId != *b.logicalDeviceId) {
				return *a.logicalDeviceId < *b.logicalDeviceId;
			}
			return a.catalogId < b.catalogId;
		}
	};

	/// Takes ownership of provider instances; creates emit routers.
	void RegisterProviders(std::vector<std::unique_ptr<IStreamProvider>> providers);
	/// Runs discovery, winner selection, and populates `registry_` (once per coordinator lifetime).
	void ResolveRegistry(WorkloadPid workloadPid);
	/// Hands the session services to every provider and sets the present source's locked-pid notifications.
	void WirePresentSource_(IPresentSource* presentSource);
	/// Returns cached hierarchical catalog; runs resolve first when `resolved_` is false.
	[[nodiscard]] StreamCatalog GetStreamCatalog() const;
	void MaterializeWorkloadStaticStreams(WorkloadPid workloadPid);
	void RefreshCatalogFromWorkloadDiscovery_(WorkloadPid workloadPid);
	void SubscribeToStreams(std::span<const StreamSubscribeRequest> requests, IEventSink& sink);
	void WithPresentIngestPaused(const std::function<void()>& body);
	[[nodiscard]] bool RegisterSubscription_(std::string_view catalogId, std::optional<LogicalDeviceId> logicalDeviceId,
											 std::optional<uint64_t> pollPeriodNs, IEventSink& sink);

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(std::string_view catalogId,
																 std::optional<LogicalDeviceId> logicalDeviceId) const;

	[[nodiscard]] std::optional<uint64_t> PollPeriodForBinding_(const ResolvedStreamBinding& binding) const;
	[[nodiscard]] IEventSink& ActiveEmitSink_() const { return *emitRouter_; }
	[[nodiscard]] IEventSink& DerivedEmitSink_() const { return *derivedEmitSink_; }
	/// Assigns or reuses a logical device id by correlating provider device fingerprints.
	[[nodiscard]] LogicalDeviceId AssignLogicalDevice_(const DeviceFingerprint& fingerprint);
	[[nodiscard]] std::span<const std::pair<DeviceFingerprint, LogicalDeviceId>> LogicalDeviceAssignments() const
	{
		return fingerprintAssignments_;
	}

	void MaterializeWinnerBinding_(const OverlapKey_& key, const ResolveCandidate& winner);
	void ReplaceOrMaterializeDerivedWinner_(const OverlapKey_& key, const ResolveCandidate& winner);
	void RemoveBindingForStreamId_(StreamId streamId);

	/// Recomputes required bindings from subscriptions (+ derived inputs) and activates providers.
	void ReconcileActivation_();
	/// Adds upstream non-static inputs for derived subscriptions into \p required.
	void ExpandRequiredWithDerivedInputs_(std::set<OverlapKey_, OverlapKeyLess_>& required) const;
	void DeactivateProviders_();
	void ApplyActivation_(WorkloadPid workloadPid, const std::set<OverlapKey_, OverlapKeyLess_>& required);
	[[nodiscard]] WorkloadPid BuildActivateWorkloadPid_() const;
	[[nodiscard]] present::PresentRecorderProvider* PresentProvider_();
	[[nodiscard]] std::optional<ResolvedStreamEntry> FindEntryByCatalog_(
		std::string_view catalogId, std::optional<LogicalDeviceId> logicalDeviceId) const;
	[[nodiscard]] std::optional<ResolvedStreamEntry> FindEntryByStreamId_(StreamId streamId) const;
	void RebuildSubscriptionRoutes_();

	/// Frame claims of ingested presents; declared before providers_ so it outlives them.
	FrameClaimBus frameClaims_;
	std::vector<ProviderInstance_> providers_;
	StreamRegistry registry_;
	std::unique_ptr<CoordinatorRouterSink> emitRouter_;
	std::unique_ptr<CoordinatorDerivedRouterSink> derivedEmitSink_;
	PollScheduler pollScheduler_;
	/// Minimum poll period requested per scope across active subscriptions.
	std::map<OverlapKey_, uint64_t, OverlapKeyLess_> requestedPeriodNsByScope_;
	/// Canonical fingerprint → logical device assignments from resolve.
	std::vector<std::pair<DeviceFingerprint, LogicalDeviceId>> fingerprintAssignments_;
	/// Public hierarchical catalog built at end of resolve.
	StreamCatalog catalog_;
	uint32_t nextLogicalDeviceId_ = 1;
	uint32_t nextStreamId_ = 1;
	std::vector<SubscriptionRecord_> subscriptions_;
	bool resolved_ = false;
	bool active_ = false;
	/// Workload-bound catalog rows are \c Pending until presenter lock materialize.
	bool catalogWorkloadLocked_ = false;
	/// Guards registry resolve, subscription records, and provider activation (recursive).
	mutable std::recursive_mutex resolveMutex_;
	/// Session present source (Frame channel handler), or null for catalog-only coordinators.
	IPresentSource* presentSource_ = nullptr;
};

struct StreamCoordinator::Impl : StreamCoordinatorImpl
{
};

/// Builds the default bundled primary and derived providers for production capture.
[[nodiscard]] std::vector<std::unique_ptr<IStreamProvider>> CreateCoreStreamProviders(
	PollScheduler& pollScheduler, StreamRegistry& registry, StreamCoordinatorImpl& coordinator);
} // namespace pmon::lin::msr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamCoordinator.h>
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamPollSchedule.h>

#include "CoordinatorRouterSink.h"
#include "CatalogAvailabilityResolver.h"
#include "DeviceFingerprint.h"
#include "IStreamProvider.h"
#include "MeasurementInternalIds.h"
#include "Measurement/IEventSink.h"
#include "StreamCoordinatorImpl.h"
#include "StreamRegistry.h"
#include "PresentRecorderProvider.h"

#include <Measurement/IPresentSource.h>

#include <Measurement/LogicalDeviceDescriptor.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>
#include <ranges>

namespace pmon::lin::msr {
namespace vi = std::views;

namespace {
[[nodiscard]] WorkloadPid MakeDiscoveryWorkloadPid() { return WorkloadPid{static_cast<int>(getpid())}; }

[[nodiscard]] bool ProviderDeviceBundleValid_(const ProviderDeviceCatalog& device)
{
	return device.deviceId.has_value() == device.fingerprint.has_value();
}

[[nodiscard]] std::map<StreamCoordinatorImpl::OverlapKey_, ResolveCandidate, StreamCoordinatorImpl::OverlapKeyLess_>
SelectWinners_(const std::map<LogicalDeviceId, std::vector<ResolveCandidate>>& scopedCandidates,
			   const std::vector<ResolveCandidate>& devicelessCandidates)
{
	std::map<StreamCoordinatorImpl::OverlapKey_, ResolveCandidate, StreamCoordinatorImpl::OverlapKeyLess_> winnerByKey;
	{
		std::map<std::string, ResolveCandidate> bestDevicelessForId;
		for (const ResolveCandidate& candidate : devicelessCandidates) {
			auto it = bestDevicelessForId.find(candidate.catalogId);
			if (it == bestDevicelessForId.end() || candidate.priority > it->second.priority) {
				bestDevicelessForId[candidate.catalogId] = candidate;
			}
		}
		for (const auto& [catalogId, winner] : bestDevicelessForId) {
			winnerByKey[StreamCoordinatorImpl::OverlapKey_{.logicalDeviceId = std::nullopt, .catalogId = catalogId}] =
				winner;
		}
	}
	for (const auto& [logicalDeviceId, candidates] : scopedCandidates) {
		std::map<std::string, ResolveCandidate> bestForId;
		for (const ResolveCandidate& candidate : candidates) {
			auto it = bestForId.find(candidate.catalogId);
			if (it == bestForId.end() || candidate.priority > it->second.priority) {
				bestForId[candidate.catalogId] = candidate;
			}
		}
		for (const auto& [catalogId, winner] : bestForId) {
			winnerByKey[StreamCoordinatorImpl::OverlapKey_{.logicalDeviceId = logicalDeviceId,
														   .catalogId = catalogId}] = winner;
		}
	}
	return winnerByKey;
}

[[nodiscard]] std::optional<LogicalDeviceId> LogicalDeviceForBundle_(const ProviderDeviceCatalog& device,
																	 StreamCoordinatorImpl& coordinator)
{
	if (!device.fingerprint) {
		return std::nullopt;
	}
	return coordinator.AssignLogicalDevice_(*device.fingerprint);
}

enum class CatalogResolvePhase_
{
	Bootstrap,
	WorkloadLocked,
};

[[nodiscard]] bool BindingNeedsWorkloadResolve_(const StreamBindingRequirement binding)
{
	return binding == StreamBindingRequirement::WorkloadPid || binding == StreamBindingRequirement::Both;
}

[[nodiscard]] bool DeferWorkloadCatalogResolveUntilLock_(const std::string_view catalogId)
{
	return catalogId == "#steam_app_id" || catalogId == "#steam_app_name" || catalogId == "#workload_name";
}

struct PrimaryCatalogDraft
{
	std::optional<LogicalDeviceId> scope;
	std::string catalogId;
	std::string csvColumnName;
	int exportOrdinal = 0;
	StreamVisibility visibility = StreamVisibility::Public;
	StreamDelivery delivery = StreamDelivery::Event;
	bool available = false;
	StreamBindingRequirement streamBinding = StreamBindingRequirement::None;
	StreamValueFormat valueFormat{};
	StreamPollSchedule pollSchedule{};
	StreamAggregationBinding aggregationBinding{};
};

[[nodiscard]] CatalogStreamEntry CatalogLeafFromExport_(
	const std::string& catalogId, const std::string& csvColumnName, const int exportOrdinal,
	const StreamVisibility visibility, const StreamDelivery delivery, const std::optional<StreamId> streamId,
	const StreamBindingRequirement streamBinding, const bool providerMarkedAvailable, const bool workloadCatalogLocked,
	const StreamValueFormat& valueFormat, const StreamPollSchedule& pollSchedule,
	const StreamAggregationBinding& aggregationBinding)
{
	CatalogStreamEntry leaf{.catalogId = catalogId,
							.csvColumnName = csvColumnName,
							.exportOrdinal = exportOrdinal,
							.visibility = visibility,
							.delivery = delivery,
							.streamId = streamId,
							.valueFormat = valueFormat,
							.pollSchedule = pollSchedule,
							.aggregationBinding = aggregationBinding,
							.streamBinding = streamBinding,
							.availability = ListCatalogAvailability(streamBinding, providerMarkedAvailable,
																	streamId.has_value(), workloadCatalogLocked)};
	return leaf;
}

[[nodiscard]] ResolveCandidate MakeCandidate_(const std::size_t providerIndex, IStreamProvider& provider,
											  const ProviderDeviceCatalog& device,
											  const ProviderStreamCatalogEntry& streamEntry,
											  const std::optional<LogicalDeviceId> logicalDeviceId)
{
	return ResolveCandidate{.provider = &provider,
							.catalogId = streamEntry.catalogId,
							.csvColumnName = streamEntry.csvColumnName,
							.exportOrdinal = streamEntry.exportOrdinal,
							.visibility = streamEntry.visibility,
							.logicalDeviceId = logicalDeviceId,
							.providerDeviceId = device.deviceId,
							.priority = streamEntry.priority,
							.streamBinding = streamEntry.streamBinding,
							.delivery = streamEntry.delivery,
							.inputCatalogIds = streamEntry.inputCatalogIds,
							.providerIndex = providerIndex,
							.valueFormat = streamEntry.valueFormat,
							.pollSchedule = streamEntry.pollSchedule,
							.aggregationBinding = streamEntry.aggregationBinding};
}

void IngestPrimaryStreamProposal_(const std::size_t providerIndex, IStreamProvider& provider,
								  const ProviderDeviceCatalog& device, const ProviderStreamCatalogEntry& streamEntry,
								  const std::optional<LogicalDeviceId> logicalDeviceId,
								  const CatalogResolvePhase_ phase,
								  std::map<LogicalDeviceId, std::vector<ResolveCandidate>>& scopedCandidates,
								  std::vector<ResolveCandidate>& devicelessCandidates,
								  std::vector<PrimaryCatalogDraft>& drafts)
{
	AuditPollScheduleCatalogContract(streamEntry.catalogId, streamEntry.pollSchedule);
	drafts.push_back({.scope = logicalDeviceId,
					  .catalogId = streamEntry.catalogId,
					  .csvColumnName = streamEntry.csvColumnName,
					  .exportOrdinal = streamEntry.exportOrdinal,
					  .visibility = streamEntry.visibility,
					  .delivery = streamEntry.delivery,
					  .available = streamEntry.available,
					  .streamBinding = streamEntry.streamBinding,
					  .valueFormat = streamEntry.valueFormat,
					  .pollSchedule = streamEntry.pollSchedule,
					  .aggregationBinding = streamEntry.aggregationBinding});
	if (!streamEntry.available) {
		return;
	}
	if (phase == CatalogResolvePhase_::Bootstrap && BindingNeedsWorkloadResolve_(streamEntry.streamBinding) &&
		DeferWorkloadCatalogResolveUntilLock_(streamEntry.catalogId)) {
		return;
	}
	ResolveCandidate candidate = MakeCandidate_(providerIndex, provider, device, streamEntry, logicalDeviceId);
	if (logicalDeviceId) {
		scopedCandidates[*logicalDeviceId].push_back(std::move(candidate));
	} else {
		devicelessCandidates.push_back(std::move(candidate));
	}
}

void IngestPrimaryCatalogs_(const std::size_t providerIndex, IStreamProvider& provider,
							const std::vector<ProviderDeviceCatalog>& catalogs, StreamCoordinatorImpl& coordinator,
							const CatalogResolvePhase_ phase,
							std::map<LogicalDeviceId, std::vector<ResolveCandidate>>& scopedCandidates,
							std::vector<ResolveCandidate>& devicelessCandidates,
							std::vector<PrimaryCatalogDraft>& drafts)
{
	for (const ProviderDeviceCatalog& device : catalogs) {
		if (!ProviderDeviceBundleValid_(device)) {
			spdlog::error("provider {} device catalog: deviceId and fingerprint must both be set or both unset",
						  provider.ProviderNamespace());
			continue;
		}
		const std::optional<LogicalDeviceId> logicalDeviceId = LogicalDeviceForBundle_(device, coordinator);
		for (const ProviderStreamCatalogEntry& streamEntry : device.streams) {
			IngestPrimaryStreamProposal_(providerIndex, provider, device, streamEntry, logicalDeviceId, phase,
										 scopedCandidates, devicelessCandidates, drafts);
		}
	}
}

void IngestDerivedCatalogs_(const std::size_t providerIndex, IDerivedStreamProvider& provider,
							const std::vector<ProviderDeviceCatalog>& catalogs, StreamCoordinatorImpl& coordinator,
							std::vector<ResolveCandidate>& derivedCandidates)
{
	for (const ProviderDeviceCatalog& device : catalogs) {
		if (!ProviderDeviceBundleValid_(device)) {
			spdlog::error("derived provider {} device catalog: deviceId and fingerprint must both be set or both unset",
						  provider.ProviderNamespace());
			continue;
		}
		const std::optional<LogicalDeviceId> logicalDeviceId = LogicalDeviceForBundle_(device, coordinator);
		for (const ProviderStreamCatalogEntry& streamEntry : device.streams) {
			if (streamEntry.inputCatalogIds.empty()) {
				spdlog::error("derived provider {} catalog entry {} must declare inputCatalogIds",
							  provider.ProviderNamespace(), streamEntry.catalogId);
			}
			AuditPollScheduleCatalogContract(streamEntry.catalogId, streamEntry.pollSchedule);
			derivedCandidates.push_back(MakeCandidate_(providerIndex, provider, device, streamEntry, logicalDeviceId));
		}
	}
}

struct CatalogScopeKey_
{
	std::optional<LogicalDeviceId> scope;
	std::string catalogId;

	[[nodiscard]] bool operator<(const CatalogScopeKey_& other) const
	{
		if (scope.has_value() != other.scope.has_value()) {
			return scope.has_value() < other.scope.has_value();
		}
		if (scope && other.scope && *scope != *other.scope) {
			return *scope < *other.scope;
		}
		return catalogId < other.catalogId;
	}
};

[[nodiscard]] StreamCatalog BuildStreamCatalog_(
	const StreamRegistry& registry, const std::span<const PrimaryCatalogDraft> primaryDrafts,
	const std::span<const std::pair<DeviceFingerprint, LogicalDeviceId>> fingerprintAssignments,
	const bool workloadCatalogLocked)
{
	std::map<CatalogScopeKey_, CatalogStreamEntry> merged;
	for (const ResolvedStreamEntry& entry : registry.Entries()) {
		const CatalogScopeKey_ key{.scope = entry.logicalDeviceId, .catalogId = entry.catalogId};
		merged[key] =
			CatalogLeafFromExport_(entry.catalogId, entry.csvColumnName, entry.exportOrdinal, entry.visibility,
								   entry.delivery, entry.streamId, entry.streamBinding, true, workloadCatalogLocked,
								   entry.valueFormat, entry.pollSchedule, entry.aggregationBinding);
	}
	for (const PrimaryCatalogDraft& draft : primaryDrafts) {
		const CatalogScopeKey_ key{.scope = draft.scope, .catalogId = draft.catalogId};
		if (merged.contains(key)) {
			continue;
		}
		merged[key] = CatalogLeafFromExport_(draft.catalogId, draft.csvColumnName, draft.exportOrdinal,
											 draft.visibility, draft.delivery, std::nullopt, draft.streamBinding,
											 draft.available, workloadCatalogLocked, draft.valueFormat,
											 draft.pollSchedule, draft.aggregationBinding);
	}

	StreamCatalog catalog;
	for (const auto& [key, leaf] : merged) {
		if (!key.scope) {
			catalog.global.push_back(leaf);
		}
	}
	std::sort(catalog.global.begin(), catalog.global.end(),
			  [](const CatalogStreamEntry& a, const CatalogStreamEntry& b) { return a.catalogId < b.catalogId; });

	for (const auto& [fingerprint, logicalDeviceId] : fingerprintAssignments) {
		DeviceStreamCatalog section{
			.device = LogicalDeviceDescriptor{.id = logicalDeviceId, .name = fingerprint.deviceName}, .streams = {}};
		for (const auto& [key, leaf] : merged) {
			if (key.scope && *key.scope == logicalDeviceId) {
				section.streams.push_back(leaf);
			}
		}
		std::sort(section.streams.begin(), section.streams.end(),
				  [](const CatalogStreamEntry& a, const CatalogStreamEntry& b) { return a.catalogId < b.catalogId; });
		if (!section.streams.empty()) {
			catalog.devices.push_back(std::move(section));
		}
	}
	return catalog;
}
} // namespace

void StreamCoordinatorImpl::MaterializeWinnerBinding_(const OverlapKey_& key, const ResolveCandidate& winner)
{
	const StreamId streamId{nextStreamId_++};
	registry_.AddResolved(ResolvedStreamEntry{.streamId = streamId,
											  .catalogId = key.catalogId,
											  .csvColumnName = winner.csvColumnName,
											  .exportOrdinal = winner.exportOrdinal,
											  .visibility = winner.visibility,
											  .logicalDeviceId = key.logicalDeviceId,
											  .streamBinding = winner.streamBinding,
											  .delivery = winner.delivery,
											  .inputCatalogIds = winner.inputCatalogIds,
											  .priority = winner.priority,
											  .valueFormat = winner.valueFormat,
											  .pollSchedule = winner.pollSchedule,
											  .aggregationBinding = winner.aggregationBinding});
	providers_[winner.providerIndex].bindings.push_back(ResolvedStreamBinding{
		.logicalDeviceId = key.logicalDeviceId,
		.streamId = streamId,
		.catalogId = key.catalogId,
		.providerDeviceId = winner.providerDeviceId,
	});
}

void StreamCoordinatorImpl::RemoveBindingForStreamId_(const StreamId streamId)
{
	for (ProviderInstance_& instance : providers_) {
		std::erase_if(instance.bindings,
					  [streamId](const ResolvedStreamBinding& binding) { return binding.streamId == streamId; });
	}
}

void StreamCoordinatorImpl::ReplaceOrMaterializeDerivedWinner_(const OverlapKey_& key, const ResolveCandidate& winner)
{
	if (const std::optional<ResolvedStreamEntry> existing = FindEntryByCatalog_(key.catalogId, key.logicalDeviceId)) {
		if (winner.priority <= existing->priority) {
			return;
		}
		RemoveBindingForStreamId_(existing->streamId);
		registry_.RemoveResolved(existing->streamId);
	}
	if (!winner.inputCatalogIds.empty()) {
		registry_.IndexCatalogUpstreamDependencies(key.catalogId, winner.inputCatalogIds);
	}
	MaterializeWinnerBinding_(key, winner);
}

StreamCoordinator::StreamCoordinator(std::vector<std::unique_ptr<IStreamProvider>> providers)
{
	impl_ = std::make_unique<Impl>();
	impl_->RegisterProviders(std::move(providers));
	impl_->ResolveRegistry(MakeDiscoveryWorkloadPid());
}

StreamCoordinator::StreamCoordinator(std::unique_ptr<Impl> impl)
	: impl_(std::move(impl))
{}

StreamCoordinator::~StreamCoordinator() = default;

StreamCoordinatorImpl::~StreamCoordinatorImpl()
{
	// Providers drop their session registrations first, so nothing listens on the claim bus or the frame dispatcher
	// once the source handlers are cleared below.
	for (ProviderInstance_& instance : providers_) {
		instance.provider->UnbindSession();
	}
	// Unhooked before taking resolveMutex_: clearing waits for an in-flight handler call, and the locked-pid
	// handler takes resolveMutex_ itself.
	if (presentSource_ != nullptr) {
		presentSource_->SetLockedPidHandler({});
		presentSource_->SetPresentHandler({});
	}
	std::lock_guard lock(resolveMutex_);
	if (emitRouter_) {
		pollScheduler_.RunWithCallbacksPaused(
			[this] { emitRouter_->ReconfigureProviders([this] { DeactivateProviders_(); }); });
		emitRouter_->SetSubscriptionRoutes({});
		emitRouter_->SetDerivedPreSinks({});
	}
	subscriptions_.clear();
	requestedPeriodNsByScope_.clear();
}

std::unique_ptr<StreamCoordinator> StreamCoordinator::CreateWithCoreProviders(IPresentSource* presentSource)
{
	auto impl = std::make_unique<Impl>();
	impl->RegisterProviders(CreateCoreStreamProviders(impl->pollScheduler_, impl->registry_, *impl));
	impl->WirePresentSource_(presentSource);
	impl->ResolveRegistry(MakeDiscoveryWorkloadPid());
	return std::unique_ptr<StreamCoordinator>(new StreamCoordinator(std::move(impl)));
}

StreamCatalog StreamCoordinator::GetStreamCatalog() const { return impl_->GetStreamCatalog(); }

void StreamCoordinator::MaterializeWorkloadStaticStreams(const int workloadPid)
{
	impl_->MaterializeWorkloadStaticStreams(WorkloadPid{workloadPid});
}

void StreamCoordinator::SubscribeToStreams(const std::span<const StreamSubscribeRequest> requests, IEventSink& sink)
{
	impl_->SubscribeToStreams(requests, sink);
}

void StreamCoordinator::WithPresentIngestPaused(const std::function<void()>& body)
{
	impl_->WithPresentIngestPaused(body);
}

std::optional<StreamPayload> StreamCoordinator::QueryStaticStream(
	const std::string_view catalogId, const std::optional<LogicalDeviceId> logicalDeviceId) const
{
	return impl_->QueryStaticStream(catalogId, logicalDeviceId);
}

std::optional<StreamResolvedDescriptor> StreamCoordinator::DescribeStream(const StreamId streamId) const
{
	const std::optional<ResolvedStreamEntry> entry = impl_->registry_.FindByStreamId(streamId);
	if (!entry) {
		return std::nullopt;
	}
	return StreamResolvedDescriptor{.streamBinding = entry->streamBinding,
									.delivery = entry->delivery,
									.logicalDeviceId = entry->logicalDeviceId,
									.catalogId = entry->catalogId,
									.aggregationBinding = entry->aggregationBinding};
}

void StreamCoordinatorImpl::RegisterProviders(std::vector<std::unique_ptr<IStreamProvider>> providers)
{
	for (auto& provider : providers) {
		ProviderInstance_ instance{};
		instance.provider = std::move(provider);
		providers_.push_back(std::move(instance));
	}
	emitRouter_ = std::make_unique<CoordinatorRouterSink>();
	derivedEmitSink_ = std::make_unique<CoordinatorDerivedRouterSink>(*emitRouter_);
}

std::optional<uint64_t> StreamCoordinatorImpl::PollPeriodForBinding_(const ResolvedStreamBinding& binding) const
{
	const OverlapKey_ key{.logicalDeviceId = binding.logicalDeviceId, .catalogId = binding.catalogId};
	const auto it = requestedPeriodNsByScope_.find(key);
	if (it == requestedPeriodNsByScope_.end()) {
		return std::nullopt;
	}
	return it->second;
}

LogicalDeviceId StreamCoordinatorImpl::AssignLogicalDevice_(const DeviceFingerprint& fingerprint)
{
	for (const auto& [existing, logicalDeviceId] : fingerprintAssignments_) {
		if (FingerprintsMerge(existing, fingerprint)) {
			return logicalDeviceId;
		}
	}

	const LogicalDeviceId assigned{nextLogicalDeviceId_++};
	fingerprintAssignments_.emplace_back(fingerprint, assigned);
	return assigned;
}

void StreamCoordinatorImpl::ResolveRegistry(const WorkloadPid workloadPid)
{
	std::lock_guard lock(resolveMutex_);
	if (resolved_) {
		return;
	}
	registry_.Clear();
	catalog_ = StreamCatalog{};
	catalogWorkloadLocked_ = false;
	nextStreamId_ = 1;
	nextLogicalDeviceId_ = 1;
	fingerprintAssignments_.clear();

	std::map<LogicalDeviceId, std::vector<ResolveCandidate>> scopedPrimaryCandidates;
	std::vector<ResolveCandidate> devicelessPrimaryCandidates;
	std::vector<PrimaryCatalogDraft> primaryDrafts;

	for (auto&& [pi, instance] : providers_ | vi::enumerate) {
		if (dynamic_cast<IDerivedStreamProvider*>(instance.provider.get()) != nullptr) {
			continue;
		}
		const auto deviceCatalogs = instance.provider->DiscoverStreamsByDevice(workloadPid);
		IngestPrimaryCatalogs_(pi, *instance.provider, deviceCatalogs, *this, CatalogResolvePhase_::Bootstrap,
							   scopedPrimaryCandidates, devicelessPrimaryCandidates, primaryDrafts);
	}

	const auto primaryWinners = SelectWinners_(scopedPrimaryCandidates, devicelessPrimaryCandidates);
	for (auto& instance : providers_) {
		instance.bindings.clear();
	}
	for (const auto& [key, winner] : primaryWinners) {
		if (!winner.inputCatalogIds.empty()) {
			registry_.IndexCatalogUpstreamDependencies(key.catalogId, winner.inputCatalogIds);
		}
		MaterializeWinnerBinding_(key, winner);
	}

	std::vector<ResolveCandidate> derivedCandidates;
	for (auto&& [pi, instance] : providers_ | vi::enumerate) {
		auto* derived = dynamic_cast<IDerivedStreamProvider*>(instance.provider.get());
		if (derived == nullptr) {
			continue;
		}
		IngestDerivedCatalogs_(pi, *derived, derived->DiscoverStreamsByDevice(workloadPid), *this, derivedCandidates);
	}

	const std::vector<ResolveCandidate> availableDerived =
		FilterAvailableDerivedCandidates(registry_, derivedCandidates);

	std::map<LogicalDeviceId, std::vector<ResolveCandidate>> scopedDerivedCandidates;
	std::vector<ResolveCandidate> devicelessDerivedCandidates;
	for (const ResolveCandidate& candidate : availableDerived) {
		if (candidate.logicalDeviceId) {
			scopedDerivedCandidates[*candidate.logicalDeviceId].push_back(candidate);
		} else {
			devicelessDerivedCandidates.push_back(candidate);
		}
	}
	const auto derivedWinners = SelectWinners_(scopedDerivedCandidates, devicelessDerivedCandidates);
	for (const auto& [key, winner] : derivedWinners) {
		ReplaceOrMaterializeDerivedWinner_(key, winner);
	}

	resolved_ = true;
	for (auto& [fingerprint, logicalDeviceId] : fingerprintAssignments_) {
		(void)logicalDeviceId;
		if (fingerprint.deviceName.empty() && fingerprint.pciBdf) {
			fingerprint.deviceName = ReadPciDeviceDisplayName(*fingerprint.pciBdf);
		}
	}
	catalog_ = BuildStreamCatalog_(registry_, primaryDrafts, fingerprintAssignments_, catalogWorkloadLocked_);
	spdlog::info("stream coordinator resolved {} catalog stream(s) across {} logical device(s)",
				 registry_.Entries().size(), fingerprintAssignments_.size());
}

void StreamCoordinatorImpl::RefreshCatalogFromWorkloadDiscovery_(const WorkloadPid workloadPid)
{
	std::vector<PrimaryCatalogDraft> drafts;
	std::map<LogicalDeviceId, std::vector<ResolveCandidate>> scopedCandidates;
	std::vector<ResolveCandidate> devicelessCandidates;
	for (auto&& [pi, instance] : providers_ | vi::enumerate) {
		if (dynamic_cast<IDerivedStreamProvider*>(instance.provider.get()) != nullptr) {
			continue;
		}
		const auto deviceCatalogs = instance.provider->DiscoverStreamsByDevice(workloadPid);
		IngestPrimaryCatalogs_(pi, *instance.provider, deviceCatalogs, *this, CatalogResolvePhase_::WorkloadLocked,
							   scopedCandidates, devicelessCandidates, drafts);
	}
	catalog_ = BuildStreamCatalog_(registry_, drafts, fingerprintAssignments_, catalogWorkloadLocked_);
}

void StreamCoordinatorImpl::MaterializeWorkloadStaticStreams(const WorkloadPid workloadPid)
{
	if (!workloadPid || workloadPid.value <= 0) {
		return;
	}
	std::lock_guard lock(resolveMutex_);
	if (!resolved_) {
		ResolveRegistry(MakeDiscoveryWorkloadPid());
	}
	catalogWorkloadLocked_ = true;

	std::map<LogicalDeviceId, std::vector<ResolveCandidate>> scopedCandidates;
	std::vector<ResolveCandidate> devicelessCandidates;
	std::vector<PrimaryCatalogDraft> drafts;

	for (auto&& [pi, instance] : providers_ | vi::enumerate) {
		if (dynamic_cast<IDerivedStreamProvider*>(instance.provider.get()) != nullptr) {
			continue;
		}
		for (const ProviderDeviceCatalog& device : instance.provider->DiscoverStreamsByDevice(workloadPid)) {
			if (!ProviderDeviceBundleValid_(device)) {
				continue;
			}
			const std::optional<LogicalDeviceId> logicalDeviceId = LogicalDeviceForBundle_(device, *this);
			for (const ProviderStreamCatalogEntry& streamEntry : device.streams) {
				if (!streamEntry.available || !DeferWorkloadCatalogResolveUntilLock_(streamEntry.catalogId)) {
					continue;
				}
				if (FindEntryByCatalog_(streamEntry.catalogId, logicalDeviceId)) {
					continue;
				}
				IngestPrimaryStreamProposal_(pi, *instance.provider, device, streamEntry, logicalDeviceId,
											 CatalogResolvePhase_::WorkloadLocked, scopedCandidates,
											 devicelessCandidates, drafts);
			}
		}
	}

	const auto winners = SelectWinners_(scopedCandidates, devicelessCandidates);
	for (const auto& [key, winner] : winners) {
		if (FindEntryByCatalog_(key.catalogId, key.logicalDeviceId)) {
			continue;
		}
		if (!winner.inputCatalogIds.empty()) {
			registry_.IndexCatalogUpstreamDependencies(key.catalogId, winner.inputCatalogIds);
		}
		MaterializeWinnerBinding_(key, winner);
	}

	RefreshCatalogFromWorkloadDiscovery_(workloadPid);
}

present::PresentRecorderProvider* StreamCoordinatorImpl::PresentProvider_()
{
	for (auto& instance : providers_) {
		if (instance.provider->ProviderNamespace() == "pmon_present") {
			return dynamic_cast<present::PresentRecorderProvider*>(instance.provider.get());
		}
	}
	return nullptr;
}

void StreamCoordinatorImpl::WirePresentSource_(IPresentSource* presentSource)
{
	presentSource_ = presentSource;
	const ProviderServices services{
		.presentSource = presentSource_,
		.frameEvents = presentSource_ != nullptr ? presentSource_->FrameEvents() : nullptr,
		.frameClaims = &frameClaims_,
	};
	for (ProviderInstance_& instance : providers_) {
		instance.provider->BindSession(services);
	}
	if (presentSource_ != nullptr) {
		presentSource_->SetLockedPidHandler([this](const int /*pid*/) { ReconcileActivation_(); });
	}
}

StreamCatalog StreamCoordinatorImpl::GetStreamCatalog() const
{
	if (!resolved_) {
		const_cast<StreamCoordinatorImpl*>(this)->ResolveRegistry(MakeDiscoveryWorkloadPid());
	}
	return catalog_;
}

std::optional<ResolvedStreamEntry> StreamCoordinatorImpl::FindEntryByCatalog_(
	const std::string_view catalogId, const std::optional<LogicalDeviceId> logicalDeviceId) const
{
	for (const auto& entry : registry_.Entries()) {
		if (entry.catalogId != catalogId) {
			continue;
		}
		if (logicalDeviceId) {
			if (!entry.logicalDeviceId || *entry.logicalDeviceId != *logicalDeviceId) {
				continue;
			}
		} else if (entry.logicalDeviceId) {
			continue;
		}
		return entry;
	}
	return std::nullopt;
}

std::optional<ResolvedStreamEntry> StreamCoordinatorImpl::FindEntryByStreamId_(const StreamId streamId) const
{
	return registry_.FindByStreamId(streamId);
}

void StreamCoordinatorImpl::RebuildSubscriptionRoutes_()
{
	std::vector<SubscriptionRoute> routes;
	routes.reserve(subscriptions_.size());
	for (const SubscriptionRecord_& subscription : subscriptions_) {
		const auto entry = FindEntryByStreamId_(subscription.streamId);
		if (!entry) {
			continue;
		}
		routes.push_back(SubscriptionRoute{.sink = &subscription.sink, .streamId = subscription.streamId});
	}
	emitRouter_->SetSubscriptionRoutes(routes);
}

bool StreamCoordinatorImpl::RegisterSubscription_(const std::string_view catalogId,
												  const std::optional<LogicalDeviceId> logicalDeviceId,
												  const std::optional<uint64_t> pollPeriodNs, IEventSink& sink)
{
	const auto entry = FindEntryByCatalog_(catalogId, logicalDeviceId);
	if (!entry) {
		spdlog::error("SubscribeToStreams: unknown catalog stream {} (logical device {})", catalogId,
					  logicalDeviceId ? logicalDeviceId->value : 0);
		return false;
	}
	if (entry->delivery == StreamDelivery::Static) {
		spdlog::error("SubscribeToStreams: catalog stream {} is static and cannot be subscribed", catalogId);
		return false;
	}
	const std::optional<uint64_t> effectivePollPeriodNs =
		ClampSubscriptionPollPeriodNs(catalogId, entry->pollSchedule, pollPeriodNs);
	for (SubscriptionRecord_& subscription : subscriptions_) {
		if (&subscription.sink != &sink || subscription.streamId != entry->streamId) {
			continue;
		}
		if (effectivePollPeriodNs &&
			(!subscription.pollPeriodNs || *effectivePollPeriodNs < *subscription.pollPeriodNs)) {
			subscription.pollPeriodNs = effectivePollPeriodNs;
		}
		return true;
	}
	subscriptions_.push_back(SubscriptionRecord_{.sink = sink,
												 .streamId = entry->streamId,
												 .catalogId = std::string(catalogId),
												 .logicalDeviceId = logicalDeviceId,
												 .pollPeriodNs = effectivePollPeriodNs});
	RebuildSubscriptionRoutes_();
	return true;
}

void StreamCoordinatorImpl::WithPresentIngestPaused(const std::function<void()>& body)
{
	// Taken without resolveMutex_: ingest never takes it, and the body must not call back into the coordinator.
	if (present::PresentRecorderProvider* presentProvider = PresentProvider_()) {
		const std::unique_lock<std::mutex> ingestPause = presentProvider->PauseIngest();
		body();
		return;
	}
	body();
}

void StreamCoordinatorImpl::SubscribeToStreams(const std::span<const StreamSubscribeRequest> requests, IEventSink& sink)
{
	std::lock_guard lock(resolveMutex_);
	if (!resolved_) {
		ResolveRegistry(MakeDiscoveryWorkloadPid());
	}
	for (const StreamSubscribeRequest& request : requests) {
		(void)RegisterSubscription_(request.catalogId, request.logicalDeviceId, request.pollPeriodNs, sink);
	}
	ReconcileActivation_();
}

std::optional<StreamPayload> StreamCoordinatorImpl::QueryStaticStream(
	const std::string_view catalogId, const std::optional<LogicalDeviceId> logicalDeviceId) const
{
	if (!resolved_) {
		const_cast<StreamCoordinatorImpl*>(this)->ResolveRegistry(MakeDiscoveryWorkloadPid());
	}
	const auto entry = FindEntryByCatalog_(catalogId, logicalDeviceId);
	if (!entry || entry->delivery != StreamDelivery::Static) {
		return std::nullopt;
	}
	for (const auto& instance : providers_) {
		for (const auto& binding : instance.bindings) {
			if (binding.streamId != entry->streamId) {
				continue;
			}
			return instance.provider->QueryStaticStream(binding, BuildActivateWorkloadPid_());
		}
	}
	return std::nullopt;
}

WorkloadPid StreamCoordinatorImpl::BuildActivateWorkloadPid_() const
{
	if (presentSource_ != nullptr) {
		if (const auto pid = presentSource_->LockedPresenterPid()) {
			return WorkloadPid{*pid};
		}
	}
	return {};
}

void StreamCoordinatorImpl::ReconcileActivation_()
{
	std::lock_guard lock(resolveMutex_);
	// Present ingest reads the present provider's bindings and sink on the source thread; hold it off for the
	// whole reconfiguration. Taken before the poll pause and route lock to match the ingest path's lock order.
	std::unique_lock<std::mutex> ingestPause;
	if (present::PresentRecorderProvider* presentProvider = PresentProvider_()) {
		ingestPause = presentProvider->PauseIngest();
	}
	requestedPeriodNsByScope_.clear();
	std::set<OverlapKey_, OverlapKeyLess_> required;

	for (const SubscriptionRecord_& subscription : subscriptions_) {
		const auto entry = FindEntryByStreamId_(subscription.streamId);
		if (!entry) {
			continue;
		}
		const OverlapKey_ key{.logicalDeviceId = entry->logicalDeviceId, .catalogId = entry->catalogId};
		required.insert(key);
		if (subscription.pollPeriodNs && entry && StreamUsesSubscriptionPoll(entry->pollSchedule)) {
			const auto it = requestedPeriodNsByScope_.find(key);
			if (it == requestedPeriodNsByScope_.end() || *subscription.pollPeriodNs < it->second) {
				requestedPeriodNsByScope_[key] = *subscription.pollPeriodNs;
			}
		}
	}

	ExpandRequiredWithDerivedInputs_(required);

	if (required.empty()) {
		pollScheduler_.RunWithCallbacksPaused(
			[this] { emitRouter_->ReconfigureProviders([this] { DeactivateProviders_(); }); });
		return;
	}

	const WorkloadPid workloadPid = BuildActivateWorkloadPid_();
	ApplyActivation_(workloadPid, required);
}

void StreamCoordinatorImpl::ExpandRequiredWithDerivedInputs_(std::set<OverlapKey_, OverlapKeyLess_>& required) const
{
	std::function<void(OverlapKey_)> expandKey;
	expandKey = [&](const OverlapKey_ key) {
		for (const std::string& inputId : registry_.UpstreamCatalogIds(key.catalogId)) {
			const auto delivery = registry_.DeliveryForCatalogId(inputId);
			if (delivery == StreamDelivery::Static) {
				continue;
			}
			OverlapKey_ inputKey{.logicalDeviceId = key.logicalDeviceId, .catalogId = inputId};
			if (!FindEntryByCatalog_(inputId, key.logicalDeviceId)) {
				inputKey.logicalDeviceId = std::nullopt;
				if (!FindEntryByCatalog_(inputId, std::nullopt)) {
					continue;
				}
			}
			if (required.insert(inputKey).second) {
				expandKey(inputKey);
			}
		}
	};
	const std::vector<OverlapKey_> roots(required.begin(), required.end());
	for (const OverlapKey_& key : roots) {
		expandKey(key);
	}
}

void StreamCoordinatorImpl::DeactivateProviders_()
{
	if (!active_) {
		return;
	}
	for (auto& instance : providers_) {
		instance.provider->DeactivateAllBindings();
		instance.activeBindings.clear();
	}
	active_ = false;
}

void StreamCoordinatorImpl::ApplyActivation_(const WorkloadPid workloadPid,
											 const std::set<OverlapKey_, OverlapKeyLess_>& required)
{
	std::size_t activatedStreamCount = 0;
	pollScheduler_.RunWithCallbacksPaused([this, workloadPid, &required, &activatedStreamCount] {
		emitRouter_->ReconfigureProviders([this] { DeactivateProviders_(); });

		// Activate derived providers first so every primary bootstrap sample sees the new derived routes.
		for (auto& instance : providers_) {
			if (dynamic_cast<IDerivedStreamProvider*>(instance.provider.get()) == nullptr) {
				continue;
			}
			instance.activeBindings.clear();
			for (const auto& binding : instance.bindings) {
				const OverlapKey_ key{.logicalDeviceId = binding.logicalDeviceId, .catalogId = binding.catalogId};
				if (!required.contains(key)) {
					continue;
				}
				instance.activeBindings.push_back(binding);
				instance.provider->ActivateStreamBinding(binding, DerivedEmitSink_(), workloadPid,
														 PollPeriodForBinding_(binding));
				++activatedStreamCount;
			}
		}

		std::vector<IEventSink*> derivedSinks;
		for (auto& instance : providers_) {
			if (instance.activeBindings.empty()) {
				continue;
			}
			auto* derived = dynamic_cast<IDerivedStreamProvider*>(instance.provider.get());
			if (derived == nullptr) {
				continue;
			}
			if (auto* sink = dynamic_cast<IEventSink*>(derived)) {
				derivedSinks.push_back(sink);
			}
		}
		emitRouter_->SetDerivedPreSinks(derivedSinks);

		// Primary activation can emit bootstrap samples after derived routing is complete.
		for (auto& instance : providers_) {
			if (dynamic_cast<IDerivedStreamProvider*>(instance.provider.get()) != nullptr) {
				continue;
			}
			instance.activeBindings.clear();
			for (const auto& binding : instance.bindings) {
				const OverlapKey_ key{.logicalDeviceId = binding.logicalDeviceId, .catalogId = binding.catalogId};
				if (!required.contains(key)) {
					continue;
				}
				instance.activeBindings.push_back(binding);
				instance.provider->ActivateStreamBinding(binding, ActiveEmitSink_(), workloadPid,
														 PollPeriodForBinding_(binding));
				++activatedStreamCount;
			}
		}
	});

	pollScheduler_.NotifyScheduleChanged();
	active_ = true;
	spdlog::debug("stream coordinator activated {} stream binding(s) for {} subscribed catalog id(s)",
				  activatedStreamCount, required.size());
}
} // namespace pmon::lin::msr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DerivedStreamProviderBase.h"
#include "DeviceFingerprint.h"
#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "StreamCoordinatorImpl.h"

#include <catch2/catch_test_macros.hpp>

#include "MeasurementIpcTestHelpers.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <unistd.h>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
[[nodiscard]] msr::WorkloadPid DiscoveryWorkloadPid() { return msr::WorkloadPid{static_cast<int>(getpid())}; }

constexpr std::string_view kPrimaryGpuCatalogId = "unit.test.primary.gpu";
constexpr std::string_view kPrimaryGpuCatalogIdB = "unit.test.primary.gpu.b";
constexpr std::string_view kDerivedGpuCatalogId = "unit.test.derived.gpu";
constexpr std::string_view kMissingUpstreamCatalogId = "unit.test.missing.upstream";

class PrimaryGpuStub final : public msr::IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "unit_primary_gpu"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog gpu{};
		gpu.deviceId = msr::ProviderDeviceId{1};
		gpu.fingerprint = msr::DeviceFingerprint::GraphicsAdapter("0000:ab:00.0");
		gpu.streams = {{.catalogId = std::string(kPrimaryGpuCatalogId),
						.priority = 10,
						.streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
						.inputCatalogIds = {},
						.available = true}};
		return {gpu};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{}
	void DeactivateAllBindings() override {}
};

class SplitPrimaryGpuStub final : public msr::IStreamProvider
{
public:
	explicit SplitPrimaryGpuStub(std::string ns)
		: ns_(std::move(ns))
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return ns_; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog gpuA{};
		gpuA.deviceId = msr::ProviderDeviceId{1};
		gpuA.fingerprint = msr::DeviceFingerprint::GraphicsAdapter("0000:ab:00.0", "name-a");
		gpuA.streams = {{.catalogId = std::string(kPrimaryGpuCatalogId),
						 .priority = 10,
						 .streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
						 .inputCatalogIds = {},
						 .available = true}};
		msr::ProviderDeviceCatalog gpuB{};
		gpuB.deviceId = msr::ProviderDeviceId{1};
		gpuB.fingerprint = msr::DeviceFingerprint::GraphicsAdapter("0000:ab:00.0", "name-b");
		gpuB.streams = {{.catalogId = std::string(kPrimaryGpuCatalogIdB),
						 .priority = 10,
						 .streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
						 .inputCatalogIds = {},
						 .available = true}};
		return {gpuA, gpuB};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{}
	void DeactivateAllBindings() override {}
private:
	std::string ns_;
};

class DerivedGpuStub final : public msr::DerivedStreamProviderBase
{
public:
	DerivedGpuStub(const msr::StreamRegistry& registry, msr::StreamCoordinatorImpl& coordinator)
		: DerivedStreamProviderBase(registry, coordinator)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "unit_derived_gpu"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		observedLogicalDeviceCount = Coordinator().LogicalDeviceAssignments().size();
		if (!Coordinator().LogicalDeviceAssignments().empty()) {
			observedFirstLogicalDeviceId = Coordinator().LogicalDeviceAssignments().front().second;
		}
		std::vector<msr::ProviderDeviceCatalog> catalogs;
		msr::ProviderDeviceId nextDeviceId{1};
		for (const auto& [fingerprint, logicalDeviceId] : Coordinator().LogicalDeviceAssignments()) {
			(void)logicalDeviceId;
			msr::ProviderDeviceCatalog gpu{};
			gpu.deviceId = nextDeviceId;
			nextDeviceId = msr::ProviderDeviceId{nextDeviceId.value + 1};
			gpu.fingerprint = fingerprint;
			gpu.streams = {{.catalogId = std::string(kDerivedGpuCatalogId),
							.priority = 10,
							.streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
							.delivery = msr::StreamDelivery::Event,
							.inputCatalogIds = {std::string(kPrimaryGpuCatalogId)},
							.available = false}};
			catalogs.push_back(std::move(gpu));
		}
		return catalogs;
	}

	void OnUpstreamStreamEvent(const msr::StreamEvent&) override {}

	std::size_t observedLogicalDeviceCount = 0;
	std::optional<msr::LogicalDeviceId> observedFirstLogicalDeviceId;
};

class DerivedNeedsSplitPrimariesStub final : public msr::DerivedStreamProviderBase
{
public:
	DerivedNeedsSplitPrimariesStub(const msr::StreamRegistry& registry, msr::StreamCoordinatorImpl& coordinator)
		: DerivedStreamProviderBase(registry, coordinator)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "unit_derived_split"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		std::vector<msr::ProviderDeviceCatalog> catalogs;
		msr::ProviderDeviceId nextDeviceId{1};
		for (const auto& [fingerprint, logicalDeviceId] : Coordinator().LogicalDeviceAssignments()) {
			(void)logicalDeviceId;
			msr::ProviderDeviceCatalog gpu{};
			gpu.deviceId = nextDeviceId;
			nextDeviceId = msr::ProviderDeviceId{nextDeviceId.value + 1};
			gpu.fingerprint = fingerprint;
			gpu.streams = {{.catalogId = "unit.test.derived.split",
							.priority = 10,
							.streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
							.delivery = msr::StreamDelivery::Event,
							.inputCatalogIds = {std::string(kPrimaryGpuCatalogId), std::string(kPrimaryGpuCatalogIdB)},
							.available = false}};
			catalogs.push_back(std::move(gpu));
		}
		return catalogs;
	}

	void OnUpstreamStreamEvent(const msr::StreamEvent&) override {}
};

class DerivedGpuStubWithExtraUpstream final : public msr::DerivedStreamProviderBase
{
public:
	DerivedGpuStubWithExtraUpstream(const msr::StreamRegistry& registry, msr::StreamCoordinatorImpl& coordinator)
		: DerivedStreamProviderBase(registry, coordinator)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "unit_derived_gpu_strict"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		std::vector<msr::ProviderDeviceCatalog> catalogs;
		msr::ProviderDeviceId nextDeviceId{1};
		for (const auto& [fingerprint, logicalDeviceId] : Coordinator().LogicalDeviceAssignments()) {
			(void)logicalDeviceId;
			msr::ProviderDeviceCatalog gpu{};
			gpu.deviceId = nextDeviceId;
			nextDeviceId = msr::ProviderDeviceId{nextDeviceId.value + 1};
			gpu.fingerprint = fingerprint;
			gpu.streams = {
				{.catalogId = "unit.test.derived.strict",
				 .priority = 10,
				 .streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
				 .delivery = msr::StreamDelivery::Event,
				 .inputCatalogIds = {std::string(kPrimaryGpuCatalogId), std::string(kMissingUpstreamCatalogId)},
				 .available = false}};
			catalogs.push_back(std::move(gpu));
		}
		return catalogs;
	}

	void OnUpstreamStreamEvent(const msr::StreamEvent&) override {}
};

void ResolveImpl(msr::StreamCoordinatorImpl& impl, std::vector<std::unique_ptr<msr::IStreamProvider>> providers)
{
	impl.RegisterProviders(std::move(providers));
	impl.ResolveRegistry(DiscoveryWorkloadPid());
}
} // namespace

TEST_CASE("StreamCoordinator passes logical devices to derived discovery", "[unit][ci][measurement]")
{
	msr::StreamCoordinatorImpl impl;
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<PrimaryGpuStub>());
	auto derived = std::make_unique<DerivedGpuStub>(impl.registry_, impl);
	auto* derivedPtr = derived.get();
	providers.push_back(std::move(derived));
	ResolveImpl(impl, std::move(providers));

	REQUIRE(derivedPtr->observedLogicalDeviceCount == 1);
	REQUIRE(derivedPtr->observedFirstLogicalDeviceId.has_value());
	REQUIRE(derivedPtr->observedFirstLogicalDeviceId->value == 1);

	const auto derivedRow = pmon::lin::test::FindCatalogLeaf(impl.GetStreamCatalog(), kDerivedGpuCatalogId);
	REQUIRE(derivedRow.has_value());
	REQUIRE(derivedRow->logicalDeviceId.has_value());

	const auto primaryRow = pmon::lin::test::FindCatalogLeaf(impl.GetStreamCatalog(), kPrimaryGpuCatalogId);
	REQUIRE(primaryRow.has_value());
	REQUIRE(primaryRow->logicalDeviceId == derivedRow->logicalDeviceId);
}

TEST_CASE("StreamCoordinator derived discovery sees no GPUs when primaries register none", "[unit][ci][measurement]")
{
	msr::StreamCoordinatorImpl impl;
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto derived = std::make_unique<DerivedGpuStub>(impl.registry_, impl);
	auto* derivedPtr = derived.get();
	providers.push_back(std::move(derived));
	ResolveImpl(impl, std::move(providers));

	REQUIRE(derivedPtr->observedLogicalDeviceCount == 0);
	REQUIRE(pmon::lin::test::FindCatalogLeaf(impl.GetStreamCatalog(), kDerivedGpuCatalogId) == std::nullopt);
}

TEST_CASE("StreamCoordinator exposes derived metrics when primaries split across merge-equivalent fingerprints", "[unit][ci][measurement]")
{
	msr::StreamCoordinatorImpl impl;
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<SplitPrimaryGpuStub>("split_primary"));
	providers.push_back(std::make_unique<DerivedNeedsSplitPrimariesStub>(impl.registry_, impl));
	ResolveImpl(impl, std::move(providers));
	REQUIRE(pmon::lin::test::FindCatalogLeaf(impl.GetStreamCatalog(), "unit.test.derived.split").has_value());
}

TEST_CASE("StreamCoordinator tier-2 omits derived GPU catalogs when upstream primaries are incomplete", "[unit][ci][measurement]")
{
	msr::StreamCoordinatorImpl impl;
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<PrimaryGpuStub>());
	providers.push_back(std::make_unique<DerivedGpuStubWithExtraUpstream>(impl.registry_, impl));
	ResolveImpl(impl, std::move(providers));

	REQUIRE(pmon::lin::test::FindCatalogLeaf(impl.GetStreamCatalog(), "unit.test.derived.strict") == std::nullopt);
}

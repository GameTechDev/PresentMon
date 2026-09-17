// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "DeviceFingerprint.h"
#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamCoordinator.h"
#include "MeasurementIpcTestHelpers.h"
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
std::size_t gStubDeactivateCount = 0;

class StubProvider final : public msr::IStreamProvider
{
public:
	explicit StubProvider(std::string ns)
		: ns_(std::move(ns))
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return ns_; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams = {{.catalogId = "#cpu_util_percent",
						   .priority = 10,
						   .streamBinding = msr::StreamBindingRequirement::None,
						   .inputCatalogIds = {},
						   .available = true}};
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{
		++activateCallCount_;
	}

	void DeactivateAllBindings() override
	{
		activateCallCount_ = 0;
		++gStubDeactivateCount;
	}

	[[nodiscard]] std::size_t ActivateCallCount() const { return activateCallCount_; }
private:
	std::size_t activateCallCount_ = 0;
	std::string ns_;
};
} // namespace

TEST_CASE("StreamCoordinator activates subset of resolved measurements", "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto stub = std::make_unique<StubProvider>("stub_proc");
	auto* stubPtr = stub.get();
	providers.push_back(std::move(stub));

	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	const auto cpuRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_util_percent");
	REQUIRE(cpuRow.has_value());

	REQUIRE_FALSE(cpuRow->logicalDeviceId.has_value());

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = cpuRow->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	gStubDeactivateCount = 0;
	coordinator->SubscribeToStreams(subscribeRequests, sink);
	REQUIRE(cpuRow->entry.streamId.has_value());
	REQUIRE(stubPtr->ActivateCallCount() == 1);

	coordinator.reset();
	REQUIRE(gStubDeactivateCount >= 1);

	std::vector<std::unique_ptr<msr::IStreamProvider>> providers2;
	auto stub2 = std::make_unique<StubProvider>("stub_proc2");
	auto* stub2Ptr = stub2.get();
	providers2.push_back(std::move(stub2));
	const auto coordinator2 = std::make_unique<msr::StreamCoordinator>(std::move(providers2));
	const std::vector<msr::StreamSubscribeRequest> resubscribeRequests{
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	coordinator2->SubscribeToStreams(resubscribeRequests, sink);
	REQUIRE(stub2Ptr->ActivateCallCount() == 0);
}

class UnavailableStubProvider final : public msr::IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "stub_unavailable"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams = {{.catalogId = "unit.test.unavailable.metric",
						   .priority = 10,
						   .streamBinding = msr::StreamBindingRequirement::None,
						   .inputCatalogIds = {},
						   .available = false}};
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{}
	void DeactivateAllBindings() override {}
};

TEST_CASE("StreamCatalog lists unavailable primaries without registry streamId", "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<UnavailableStubProvider>());
	const auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	const auto leaf = pmon::lin::test::FindCatalogLeaf(*coordinator, "unit.test.unavailable.metric");
	REQUIRE(leaf.has_value());
	REQUIRE_FALSE(leaf->entry.streamId.has_value());
	REQUIRE(leaf->entry.availability == msr::StreamCatalogAvailability::Unavailable);
}

namespace {
std::size_t gDualGpuDeactivateCount = 0;

class DualGpuActivateStub final : public msr::IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "stub_dual_gpu"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog gpuA{};
		gpuA.deviceId = msr::ProviderDeviceId{1};
		gpuA.fingerprint = msr::DeviceFingerprint::GraphicsAdapter("0000:03:00.0");
		gpuA.streams = {{.catalogId = "#gpu_util_percent",
						 .priority = 10,
						 .streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
						 .inputCatalogIds = {},
						 .available = true}};
		msr::ProviderDeviceCatalog gpuB{};
		gpuB.deviceId = msr::ProviderDeviceId{2};
		gpuB.fingerprint = msr::DeviceFingerprint::GraphicsAdapter("0000:ab:00.0");
		gpuB.streams = {{.catalogId = "#gpu_util_percent",
						 .priority = 10,
						 .streamBinding = msr::StreamBindingRequirement::LogicalDeviceId,
						 .inputCatalogIds = {},
						 .available = true}};
		return {gpuA, gpuB};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding& binding, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{
		++activateCallCount_;
		if (binding.logicalDeviceId) {
			lastActivatedDeviceId_ = *binding.logicalDeviceId;
		}
	}

	void DeactivateAllBindings() override
	{
		activateCallCount_ = 0;
		lastActivatedDeviceId_.reset();
		++gDualGpuDeactivateCount;
	}

	[[nodiscard]] std::size_t ActivateCallCount() const { return activateCallCount_; }
	[[nodiscard]] const std::optional<msr::LogicalDeviceId>& LastActivatedDeviceId() const
	{
		return lastActivatedDeviceId_;
	}
private:
	std::size_t activateCallCount_ = 0;
	std::optional<msr::LogicalDeviceId> lastActivatedDeviceId_;
};
} // namespace

TEST_CASE("StreamCoordinator activates only subscribed logical device bindings", "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto stub = std::make_unique<DualGpuActivateStub>();
	auto* stubPtr = stub.get();
	providers.push_back(std::move(stub));

	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	const msr::LogicalDeviceId deviceTwo{2};
	const auto targetRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#gpu_util_percent", deviceTwo);
	REQUIRE(targetRow.has_value());
	REQUIRE(targetRow->logicalDeviceId == deviceTwo);

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = targetRow->entry.catalogId, .logicalDeviceId = deviceTwo, .pollPeriodNs = std::nullopt}};
	gDualGpuDeactivateCount = 0;
	coordinator->SubscribeToStreams(subscribeRequests, sink);
	REQUIRE(stubPtr->ActivateCallCount() == 1);
	REQUIRE(stubPtr->LastActivatedDeviceId() == deviceTwo);

	coordinator.reset();
	REQUIRE(gDualGpuDeactivateCount >= 1);
}

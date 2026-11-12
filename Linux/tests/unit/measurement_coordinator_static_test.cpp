// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "MeasurementIpcTestHelpers.h"
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#include <VulkanLayerHost/VulkanCaptureIpc.h>
#include <VulkanLayerHost/VulkanEventTransport.h>

#include <sys/socket.h>

namespace msr = pmon::lin::msr;
namespace vkp = pmon::lin::vkp;

namespace {
void SendTargetActivation(const std::string& socketSpec, const int workloadPid)
{
	const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
	REQUIRE(clientFd.has_value());
	const vkp::VulkanCaptureIpcMessage activation =
		vkp::MakeCaptureIpcTargetActivationMessage(static_cast<uint32_t>(workloadPid), 0);
	REQUIRE(send(*clientFd, &activation, sizeof(activation), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(activation)));
	close(*clientFd);
}

void EnsureCoreRegistryResolved(msr::StreamCoordinator& coordinator) { (void)coordinator.GetStreamCatalog(); }

class StaticStubProvider final : public msr::IStreamProvider
{
public:
	explicit StaticStubProvider(std::string ns)
		: ns_(std::move(ns))
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return ns_; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams = {{.catalogId = "#system_ram_total_bytes",
						   .priority = 10,
						   .streamBinding = msr::StreamBindingRequirement::None,
						   .delivery = msr::StreamDelivery::Static,
						   .inputCatalogIds = {},
						   .available = true}};
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{
		++activateCallCount_;
	}

	void DeactivateAllBindings() override { activateCallCount_ = 0; }

	[[nodiscard]] std::optional<msr::StreamPayload> QueryStaticStream(const msr::ResolvedStreamBinding& binding,
																	  msr::WorkloadPid) override
	{
		if (binding.catalogId == "#system_ram_total_bytes") {
			return static_cast<std::uint64_t>(16ULL * 1024 * 1024 * 1024);
		}
		return std::nullopt;
	}

	[[nodiscard]] std::size_t ActivateCallCount() const { return activateCallCount_; }
private:
	std::size_t activateCallCount_ = 0;
	std::string ns_;
};
} // namespace

TEST_CASE("StreamCoordinator resolves registry at creation without presenter IPC", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	const msr::StreamCatalog catalog = coordinator->GetStreamCatalog();
	REQUIRE((!catalog.global.empty() || !catalog.devices.empty()));
}

TEST_CASE("StreamCoordinator rejects SubscribeToStreams for static catalog ids", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	EnsureCoreRegistryResolved(*coordinator);
	const auto maxRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#gpu_core_clock_max_mhz");
	if (!maxRow.has_value()) {
		SKIP("No GPU max core clock static stream on this machine");
	}
	REQUIRE(maxRow->entry.delivery == msr::StreamDelivery::Static);

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{{.catalogId = maxRow->entry.catalogId,
																	  .logicalDeviceId = maxRow->logicalDeviceId,
																	  .pollPeriodNs = std::nullopt}};
	coordinator->SubscribeToStreams(subscribeRequests, sink);
}

TEST_CASE("StreamCoordinator QueryStaticStream routes to provider without activation", "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto stub = std::make_unique<StaticStubProvider>("stub_static");
	auto* stubPtr = stub.get();
	providers.push_back(std::move(stub));

	const auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	const auto row = pmon::lin::test::FindCatalogLeaf(*coordinator, "#system_ram_total_bytes");
	REQUIRE(row.has_value());
	REQUIRE(row->entry.delivery == msr::StreamDelivery::Static);
	REQUIRE(stubPtr->ActivateCallCount() == 0);

	const auto value = coordinator->QueryStaticStream("#system_ram_total_bytes", std::nullopt);
	REQUIRE(value.has_value());
	REQUIRE(stubPtr->ActivateCallCount() == 0);
	const auto* bytes = std::get_if<std::uint64_t>(&*value);
	REQUIRE(bytes != nullptr);
	REQUIRE(*bytes == 16ULL * 1024 * 1024 * 1024);
}

TEST_CASE("StreamCoordinator lists fdinfo GPU metrics available before presenter lock", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	EnsureCoreRegistryResolved(*coordinator);
	const auto utilRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#gpu_util_percent");
	if (!utilRow.has_value()) {
		SKIP("No GPU util catalog row (no Intel render nodes on this machine)");
	}
	REQUIRE(utilRow->logicalDeviceId.has_value());
	if (!utilRow->entry.streamId) {
		SKIP("No fdinfo util stream marked available for this GPU");
	}
	REQUIRE(utilRow->entry.streamId.has_value());

	const auto vramRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#vram_used_bytes", *utilRow->logicalDeviceId);
	REQUIRE(vramRow.has_value());
	if (!vramRow->entry.streamId) {
		SKIP("No fdinfo VRAM fields for monitor self-pid");
	}
	REQUIRE(vramRow->entry.streamId.has_value());

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> utilSubscribeRequests{
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = utilRow->logicalDeviceId, .pollPeriodNs = std::nullopt}};
	coordinator->SubscribeToStreams(utilSubscribeRequests, sink);
}

TEST_CASE("StreamCoordinator lists process RSS available at bootstrap via discovery pid", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	EnsureCoreRegistryResolved(*coordinator);
	const auto rssRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#process_rss_bytes");
	REQUIRE(rssRow.has_value());
	REQUIRE(rssRow->entry.availability == msr::StreamCatalogAvailability::Available);
	REQUIRE(rssRow->entry.streamId.has_value());

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> rssSubscribeRequests{
		{.catalogId = "#process_rss_bytes", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	coordinator->SubscribeToStreams(rssSubscribeRequests, sink);
}

TEST_CASE("StreamCoordinator lists Steam static metrics pending until workload materialize", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	EnsureCoreRegistryResolved(*coordinator);
	const auto appIdRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#steam_app_id");
	REQUIRE(appIdRow.has_value());
	REQUIRE(appIdRow->entry.availability == msr::StreamCatalogAvailability::Pending);
	REQUIRE_FALSE(appIdRow->entry.streamId.has_value());
	REQUIRE(appIdRow->entry.delivery == msr::StreamDelivery::Static);

	coordinator->MaterializeWorkloadStaticStreams(static_cast<int>(getpid()));
	const auto appIdAfter = pmon::lin::test::FindCatalogLeaf(*coordinator, "#steam_app_id");
	REQUIRE(appIdAfter.has_value());
	REQUIRE(appIdAfter->entry.delivery == msr::StreamDelivery::Static);
	if (appIdAfter->entry.streamId) {
		REQUIRE(appIdAfter->entry.availability == msr::StreamCatalogAvailability::Available);
	} else {
		REQUIRE(appIdAfter->entry.availability == msr::StreamCatalogAvailability::Unavailable);
	}
}

TEST_CASE("StreamCoordinator QueryStaticStream returns nullopt for event catalog ids", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	EnsureCoreRegistryResolved(*coordinator);
	const auto row = pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_util_percent");
	REQUIRE(row.has_value());
	REQUIRE(row->entry.delivery == msr::StreamDelivery::Event);
	REQUIRE_FALSE(row->logicalDeviceId.has_value());
	REQUIRE_FALSE(coordinator->QueryStaticStream("#cpu_util_percent", std::nullopt).has_value());
}

TEST_CASE("StreamCoordinator catalog leaves carry export metadata from providers", "[unit][measurement]")
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	EnsureCoreRegistryResolved(*coordinator);
	const auto cpuUtil = pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_util_percent");
	REQUIRE(cpuUtil.has_value());
	REQUIRE(cpuUtil->entry.csvColumnName == "CPUUtilization");
	REQUIRE(cpuUtil->entry.exportOrdinal == 1800);
	REQUIRE(cpuUtil->entry.visibility == msr::StreamVisibility::Public);
	const auto cpuFrequency = pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_frequency_ghz");
	REQUIRE(cpuFrequency.has_value());
	REQUIRE(cpuFrequency->entry.csvColumnName == "CPUFrequency");
	REQUIRE(cpuFrequency->entry.valueFormat.exportScale.prefix == msr::ScalePrefix::Giga);
	REQUIRE_FALSE(pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_mhz").has_value());
	const auto clockMax = pmon::lin::test::FindCatalogLeaf(*coordinator, "#gpu_core_clock_max_mhz");
	if (clockMax.has_value()) {
		REQUIRE(clockMax->entry.visibility == msr::StreamVisibility::Private);
	}
}

class StaticClockStubProvider final : public msr::IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "stub_static_clock"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams.push_back(msr::ProviderStreamCatalogEntry{.catalogId = "#gpu_core_clock_max_mhz",
																 .csvColumnName = "GPUCoreClockMax",
																 .exportOrdinal = 500,
																 .visibility = msr::StreamVisibility::Private,
																 .priority = 10,
																 .streamBinding = msr::StreamBindingRequirement::None,
																 .delivery = msr::StreamDelivery::Static,
																 .available = true});
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{
		++activateCallCount_;
	}

	void DeactivateAllBindings() override { activateCallCount_ = 0; }

	[[nodiscard]] std::size_t ActivateCallCount() const { return activateCallCount_; }
private:
	std::size_t activateCallCount_ = 0;
};

class EventMetricStubProvider final : public msr::IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "stub_event_metric"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams.push_back(msr::ProviderStreamCatalogEntry{.catalogId = "#cpu_util_percent",
																 .csvColumnName = "CPUUtilization",
																 .exportOrdinal = 1800,
																 .visibility = msr::StreamVisibility::Public,
																 .priority = 10,
																 .streamBinding = msr::StreamBindingRequirement::None,
																 .delivery = msr::StreamDelivery::Event,
																 .available = true});
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{}

	void DeactivateAllBindings() override {}
};

TEST_CASE("StreamCoordinator rejects SubscribeToStreams for static catalog ids without activation",
		  "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto stub = std::make_unique<StaticClockStubProvider>();
	auto* stubPtr = stub.get();
	providers.push_back(std::move(stub));
	const auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	const auto maxRow = pmon::lin::test::FindCatalogLeaf(*coordinator, "#gpu_core_clock_max_mhz");
	REQUIRE(maxRow.has_value());
	REQUIRE(maxRow->entry.delivery == msr::StreamDelivery::Static);

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{{.catalogId = maxRow->entry.catalogId,
																	  .logicalDeviceId = maxRow->logicalDeviceId,
																	  .pollPeriodNs = std::nullopt}};
	coordinator->SubscribeToStreams(subscribeRequests, sink);
	REQUIRE(stubPtr->ActivateCallCount() == 0);
}

TEST_CASE("StreamCoordinator QueryStaticStream returns nullopt for event catalog ids on stub catalog",
		  "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<EventMetricStubProvider>());
	const auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	EnsureCoreRegistryResolved(*coordinator);
	const auto row = pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_util_percent");
	REQUIRE(row.has_value());
	REQUIRE(row->entry.delivery == msr::StreamDelivery::Event);
	REQUIRE_FALSE(coordinator->QueryStaticStream("#cpu_util_percent", std::nullopt).has_value());
}

TEST_CASE("StreamCoordinator catalog leaves carry export metadata from stub provider", "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<EventMetricStubProvider>());
	const auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));
	EnsureCoreRegistryResolved(*coordinator);
	const auto cpuUtil = pmon::lin::test::FindCatalogLeaf(*coordinator, "#cpu_util_percent");
	REQUIRE(cpuUtil.has_value());
	REQUIRE(cpuUtil->entry.csvColumnName == "CPUUtilization");
	REQUIRE(cpuUtil->entry.exportOrdinal == 1800);
	REQUIRE(cpuUtil->entry.visibility == msr::StreamVisibility::Public);
}

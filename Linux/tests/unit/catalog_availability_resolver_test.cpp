// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CatalogAvailabilityResolver.h"
#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "StreamRegistry.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
constexpr std::string_view kPrimary = "unit.test.resolver.primary";
constexpr std::string_view kDerivedMid = "unit.test.resolver.derived.mid";
constexpr std::string_view kDerivedTop = "unit.test.resolver.derived.top";

class StubProvider final : public msr::IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "stub"; }
	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		return {};
	}
	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<uint64_t>) override
	{}
	void DeactivateAllBindings() override {}
};

StubProvider gStubProvider;

[[nodiscard]] msr::StreamRegistry PrimaryRegistryWithDevicelessCatalog(std::string_view catalogId)
{
	msr::StreamRegistry registry;
	registry.AddResolved(msr::ResolvedStreamEntry{.streamId = msr::StreamId{1},
												  .catalogId = std::string(catalogId),
												  .logicalDeviceId = std::nullopt,
												  .priority = 10});
	return registry;
}

[[nodiscard]] msr::ResolveCandidate MakeDerivedCandidate(std::string catalogId, std::vector<std::string> inputs)
{
	return msr::ResolveCandidate{
		.provider = &gStubProvider, .catalogId = std::move(catalogId), .inputCatalogIds = std::move(inputs)};
}
} // namespace

TEST_CASE("FilterAvailableDerivedCandidates accepts derived chain to primary", "[unit][ci][measurement]")
{
	const msr::StreamRegistry primary = PrimaryRegistryWithDevicelessCatalog(kPrimary);

	const msr::ResolveCandidate mid = MakeDerivedCandidate(std::string(kDerivedMid), {std::string(kPrimary)});
	const msr::ResolveCandidate top = MakeDerivedCandidate(std::string(kDerivedTop), {std::string(kDerivedMid)});
	const std::array candidates = {mid, top};

	const std::vector<msr::ResolveCandidate> available = msr::FilterAvailableDerivedCandidates(primary, candidates);
	REQUIRE(available.size() == 2);
}

TEST_CASE("FilterAvailableDerivedCandidates rejects cyclic derived dependencies", "[unit][ci][measurement]")
{
	msr::StreamRegistry primary;
	const msr::ResolveCandidate a = MakeDerivedCandidate("unit.test.cycle.a", {"unit.test.cycle.b"});
	const msr::ResolveCandidate b = MakeDerivedCandidate("unit.test.cycle.b", {"unit.test.cycle.a"});
	const std::array candidates = {a, b};

	const std::vector<msr::ResolveCandidate> available = msr::FilterAvailableDerivedCandidates(primary, candidates);
	REQUIRE(available.empty());
}

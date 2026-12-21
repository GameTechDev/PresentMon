// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/ChainRouter.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;

namespace {
/// One listener call: change time and the chain it moved to.
using Change_ = std::pair<std::uint64_t, std::uint64_t>;

/// Gives `router` one consumer and a selection window of `windowNs`.
void Configure_(agg::ChainRouter& router, const std::int64_t windowNs)
{
	router.SetQueryConsumers(1);
	router.SetSelectionWindow(windowNs);
}
} // namespace

TEST_CASE("ChainRouter ranks by present count and ties to lowest handle", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 1000);
	router.OnSwapchainHandle(msr::GroupId{1}, 20, msr::TimestampNs{100});
	router.OnSwapchainHandle(msr::GroupId{2}, 10, msr::TimestampNs{110});
	router.OnSwapchainHandle(msr::GroupId{3}, 20, msr::TimestampNs{120});
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 20);
	CHECK(router.ChainForGroup(msr::GroupId{2}) == 10);

	// Tie: one present each, so the lowest handle wins.
	agg::ChainRouter tied;
	Configure_(tied, 1000);
	tied.OnSwapchainHandle(msr::GroupId{1}, 30, msr::TimestampNs{100});
	tied.OnSwapchainHandle(msr::GroupId{2}, 10, msr::TimestampNs{110});
	CHECK(tied.ActiveChainAt(msr::TimestampNs{200}) == 10);
}

TEST_CASE("ChainRouter returns 0 when no chain has a present in the window", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 100);
	router.OnSwapchainHandle(msr::GroupId{1}, 5, msr::TimestampNs{50});
	// The window at 200 ns is [100, 200), which does not contain the present at 50 ns.
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 0);
}

TEST_CASE("ChainRouter switches chains as the window moves and forgets groups of pruned chains",
		  "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 250);
	router.OnSwapchainHandle(msr::GroupId{1}, 1, msr::TimestampNs{100});
	router.OnSwapchainHandle(msr::GroupId{2}, 1, msr::TimestampNs{150});
	router.OnSwapchainHandle(msr::GroupId{3}, 2, msr::TimestampNs{300});
	router.OnSwapchainHandle(msr::GroupId{4}, 2, msr::TimestampNs{350});
	router.OnSwapchainHandle(msr::GroupId{5}, 2, msr::TimestampNs{400});
	CHECK(router.ActiveChainAt(msr::TimestampNs{250}) == 1);
	CHECK(router.ActiveChainAt(msr::TimestampNs{500}) == 2);
	// Chain 1 has no present in [250, 500), so its groups are forgotten; chain 2 keeps its groups.
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 0);
	CHECK(router.ChainForGroup(msr::GroupId{3}) == 2);
}

TEST_CASE("ChainRouter ignores handles while inactive and keeps its state while a lease holds it",
		  "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	router.OnSwapchainHandle(msr::GroupId{1}, 7, msr::TimestampNs{100});
	CHECK_FALSE(router.Active());
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 0);
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 0);

	router.AcquireLease();
	CHECK(router.Active());
	router.OnSwapchainHandle(msr::GroupId{1}, 7, msr::TimestampNs{150});
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 7);
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 7);

	// Dropping the last query consumer does not reset the router while the lease is held.
	router.SetQueryConsumers(1);
	router.SetQueryConsumers(0);
	CHECK(router.Active());
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 7);

	router.ReleaseLease();
	CHECK_FALSE(router.Active());
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 0);
	// An extra release is ignored.
	router.ReleaseLease();
	CHECK_FALSE(router.Active());
}

TEST_CASE("ChainRouter keeps a decided time's answer when later decisions are made", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 100);
	router.OnSwapchainHandle(msr::GroupId{1}, 1, msr::TimestampNs{10});
	router.OnSwapchainHandle(msr::GroupId{2}, 1, msr::TimestampNs{20});
	router.OnSwapchainHandle(msr::GroupId{3}, 1, msr::TimestampNs{30});
	CHECK(router.ActiveChainAt(msr::TimestampNs{50}) == 1);

	router.OnSwapchainHandle(msr::GroupId{4}, 2, msr::TimestampNs{120});
	router.OnSwapchainHandle(msr::GroupId{5}, 2, msr::TimestampNs{130});
	router.OnSwapchainHandle(msr::GroupId{6}, 2, msr::TimestampNs{140});
	router.OnSwapchainHandle(msr::GroupId{7}, 2, msr::TimestampNs{150});
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 2);

	// The decision at 50 ns is frozen, and 180 ns reads the last decision at or before it.
	CHECK(router.ActiveChainAt(msr::TimestampNs{50}) == 1);
	CHECK(router.ActiveChainAt(msr::TimestampNs{180}) == 1);
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 2);
}

TEST_CASE("ChainRouter reports each change to the listener once, including to and from none", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 100);
	std::vector<Change_> changes;
	router.SetTransitionListener(
		[&changes](const msr::TimestampNs at, const std::uint64_t chain) { changes.emplace_back(at.value, chain); });
	router.OnSwapchainHandle(msr::GroupId{1}, 5, msr::TimestampNs{50});

	CHECK(router.ActiveChainAt(msr::TimestampNs{60}) == 5);
	CHECK(router.ActiveChainAt(msr::TimestampNs{70}) == 5);
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 0);
	const std::vector<Change_> expected{{60, 5}, {200, 0}};
	CHECK(changes == expected);
}

TEST_CASE("ChainRouter joins no chain for group 0 but still counts its present", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 1000);
	router.OnSwapchainHandle(msr::GroupId{0}, 3, msr::TimestampNs{100});
	CHECK(router.ChainForGroup(msr::GroupId{0}) == 0);
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 3);
}

TEST_CASE("ChainRouter rejects a non-positive selection window", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	CHECK_THROWS_AS(router.SetSelectionWindow(0), std::invalid_argument);
	CHECK_THROWS_AS(router.SetSelectionWindow(-5), std::invalid_argument);
}

TEST_CASE("ChainRouter Clear keeps the consumers and drops the recorded state", "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	Configure_(router, 1000);
	router.OnSwapchainHandle(msr::GroupId{1}, 4, msr::TimestampNs{100});
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 4);

	router.Clear();
	CHECK(router.Active());
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 0);
	CHECK(router.ActiveChainAt(msr::TimestampNs{200}) == 0);
}

TEST_CASE("ChainRouter forgets group mappings older than the retention while their chain stays live",
		  "[unit][ci][aggregation]")
{
	agg::ChainRouter router;
	router.SetQueryConsumers(1);
	// One steady chain presenting every millisecond for five seconds; no decision is ever made, so only the age
	// bound can drop the mappings.
	for (std::uint64_t i = 1; i <= 5000; ++i) {
		router.OnSwapchainHandle(msr::GroupId{(std::uint32_t)i}, 9, msr::TimestampNs{i * 1'000'000});
	}
	CHECK(router.ChainForGroup(msr::GroupId{1}) == 0);
	CHECK(router.ChainForGroup(msr::GroupId{5000}) == 9);
}

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/DeviceRouteTable.h>
#include <VulkanLayerCore/LayerContexts.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace vlay = pmon::lin::vlay;

namespace {
/// Distinct addresses standing in for loader dispatch keys (the table never dereferences them).
std::array<int, 256> gKeys{};

/// Device contexts with distinct addresses, the values the table routes to.
std::vector<vlay::DeviceContext> MakeDevices(const std::size_t count)
{
	std::vector<vlay::DeviceContext> devices(count);
	for (std::size_t i = 0; i < count; ++i) {
		devices[i].id = (vlay::ContextId)(i + 1);
	}
	return devices;
}
} // namespace

TEST_CASE("route table finds what was inserted and nothing else", "[unit][ci][vlay]")
{
	vlay::DeviceRouteTable table;
	const std::vector<vlay::DeviceContext> devices = MakeDevices(2);
	REQUIRE(table.Insert(&gKeys[0], &devices[0]));
	REQUIRE(table.Insert(&gKeys[1], &devices[1]));
	CHECK(table.Find(&gKeys[0]) == &devices[0]);
	CHECK(table.Find(&gKeys[1]) == &devices[1]);
	CHECK(table.Find(&gKeys[2]) == nullptr);
	CHECK(table.Find(nullptr) == nullptr);
}

TEST_CASE("route table insert of an existing key replaces its device", "[unit][ci][vlay]")
{
	vlay::DeviceRouteTable table;
	const std::vector<vlay::DeviceContext> devices = MakeDevices(2);
	REQUIRE(table.Insert(&gKeys[3], &devices[0]));
	REQUIRE(table.Insert(&gKeys[3], &devices[1]));
	CHECK(table.Find(&gKeys[3]) == &devices[1]);
	table.Remove(&gKeys[3]);
	// A replaced route is one route: removing it leaves nothing behind.
	CHECK(table.Find(&gKeys[3]) == nullptr);
}

TEST_CASE("route table removal keeps the other keys reachable and frees the slot", "[unit][ci][vlay]")
{
	vlay::DeviceRouteTable table;
	const std::vector<vlay::DeviceContext> devices = MakeDevices(64);
	for (std::size_t i = 0; i < 64; ++i) {
		REQUIRE(table.Insert(&gKeys[i], &devices[i]));
	}
	// Remove every other key: the tombstones must not cut the probe chains of the keys that remain.
	for (std::size_t i = 0; i < 64; i += 2) {
		table.Remove(&gKeys[i]);
	}
	for (std::size_t i = 0; i < 64; ++i) {
		INFO("key " << i);
		CHECK(table.Find(&gKeys[i]) == (i % 2 == 0 ? nullptr : &devices[i]));
	}
	// Tombstones are reused: as many new keys fit as were removed.
	for (std::size_t i = 0; i < 64; i += 2) {
		REQUIRE(table.Insert(&gKeys[128 + i], &devices[i]));
	}
	for (std::size_t i = 0; i < 64; i += 2) {
		CHECK(table.Find(&gKeys[128 + i]) == &devices[i]);
	}
	for (std::size_t i = 1; i < 64; i += 2) {
		CHECK(table.Find(&gKeys[i]) == &devices[i]);
	}
}

TEST_CASE("route table refuses the 65th device and serves the 64 it holds", "[unit][ci][vlay]")
{
	vlay::DeviceRouteTable table;
	const std::vector<vlay::DeviceContext> devices = MakeDevices(65);
	for (std::size_t i = 0; i < vlay::DeviceRouteTable::kCapacity; ++i) {
		REQUIRE(table.Insert(&gKeys[i], &devices[i]));
	}
	CHECK_FALSE(table.Insert(&gKeys[64], &devices[64]));
	// The refused key has no route, so the core's locked lookup answers for it.
	CHECK(table.Find(&gKeys[64]) == nullptr);
	for (std::size_t i = 0; i < vlay::DeviceRouteTable::kCapacity; ++i) {
		CHECK(table.Find(&gKeys[i]) == &devices[i]);
	}
	// Once a device goes away its slot admits another.
	table.Remove(&gKeys[0]);
	CHECK(table.Insert(&gKeys[64], &devices[64]));
	CHECK(table.Find(&gKeys[64]) == &devices[64]);
	CHECK(table.Find(&gKeys[0]) == nullptr);
}

TEST_CASE("route table lookups of a removed key miss and an empty table answers null", "[unit][ci][vlay]")
{
	vlay::DeviceRouteTable table;
	CHECK(table.Find(&gKeys[5]) == nullptr);
	const std::vector<vlay::DeviceContext> devices = MakeDevices(1);
	REQUIRE(table.Insert(&gKeys[5], &devices[0]));
	table.Remove(&gKeys[5]);
	CHECK(table.Find(&gKeys[5]) == nullptr);
	// Removing an absent key is a no-op.
	table.Remove(&gKeys[6]);
	CHECK(table.Find(&gKeys[5]) == nullptr);
}

TEST_CASE("route table readers never see a foreign device while writers churn other keys", "[unit][ci][vlay]")
{
	vlay::DeviceRouteTable table;
	const std::vector<vlay::DeviceContext> stable = MakeDevices(40);
	for (std::size_t i = 0; i < stable.size(); ++i) {
		REQUIRE(table.Insert(&gKeys[i], &stable[i]));
	}
	const std::vector<vlay::DeviceContext> churn = MakeDevices(1);
	std::atomic<bool> stop{false};
	std::atomic<int> failures{0};

	std::vector<std::thread> readers;
	for (int r = 0; r < 4; ++r) {
		readers.emplace_back([&] {
			while (!stop.load()) {
				// Stable devices are never removed: they must always be found, and only with their own device.
				for (std::size_t i = 0; i < stable.size(); ++i) {
					if (table.Find(&gKeys[i]) != &stable[i]) {
						failures.fetch_add(1);
					}
				}
				// The churned key is either absent or routed to its one device, never to a stable one.
				const vlay::DeviceContext* got = table.Find(&gKeys[200]);
				if (got != nullptr && got != &churn[0]) {
					failures.fetch_add(1);
				}
			}
		});
	}
	std::thread writer([&] {
		for (int n = 0; n < 20000; ++n) {
			if (!table.Insert(&gKeys[200], &churn[0])) {
				failures.fetch_add(1);
			}
			table.Remove(&gKeys[200]);
		}
		stop.store(true);
	});
	writer.join();
	for (std::thread& reader : readers) {
		reader.join();
	}
	CHECK(failures.load() == 0);
}

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace pmon::lin::vlay {
struct DeviceContext;

/** Fixed-capacity map from a loader dispatch key to the device context it routes to. Readers (Find) take no lock and
 * allocate nothing. Writers (Insert, Remove) must be serialized by the caller; CoreState calls them under its mutex.
 * Open addressing with linear probing. Removal leaves a tombstone, so the probe chains of the other keys stay intact.
 * A failed Insert leaves the table unchanged. */
class DeviceRouteTable
{
public:
	/// Slots in the table: the number of devices routed without a lock at the same time.
	static constexpr std::size_t kCapacity = 64;

	/// Routes `key` to `device`, replacing the route of an existing key. False when the table has no free slot.
	[[nodiscard]] bool Insert(void* key, const DeviceContext* device);
	/// Removes the route of `key`, if any. The device is cleared before the key is retired, so a concurrent reader
	/// either finds the route or misses it.
	void Remove(void* key);
	/// Device routed for `key`, or null when there is no route (or it is being removed). Lock-free.
	[[nodiscard]] const DeviceContext* Find(const void* key) const noexcept;
private:
	/// One slot: its dispatch key (null when never used, the tombstone once removed) and the routed device.
	struct Slot_
	{
		/// Dispatch key; null when the slot was never used, the tombstone marker when removed.
		std::atomic<void*> key{nullptr};
		/// Routed device; null while the slot is free or being removed.
		std::atomic<const DeviceContext*> device{nullptr};
	};

	/// Marker stored in the key of a removed slot. Its address is never a dispatch key.
	static inline char tombstone_ = 0;

	/// Key value that marks a removed slot.
	[[nodiscard]] static void* Tombstone_() noexcept;
	/// First slot index probed for `key`.
	[[nodiscard]] static std::size_t Home_(const void* key) noexcept;

	/// The slots, probed in place (no allocation on any path).
	std::array<Slot_, kCapacity> slots_{};
};
} // namespace pmon::lin::vlay

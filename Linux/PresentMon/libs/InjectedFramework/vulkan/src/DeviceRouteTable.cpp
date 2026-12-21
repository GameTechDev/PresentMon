// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/DeviceRouteTable.h>

#include <cstdint>

namespace pmon::lin::vlay {
void* DeviceRouteTable::Tombstone_() noexcept { return &tombstone_; }

std::size_t DeviceRouteTable::Home_(const void* key) noexcept
{
	// Dispatch keys are heap or loader addresses; the low bits are alignment noise.
	const auto address = reinterpret_cast<std::uintptr_t>(key);
	return (std::size_t)((address >> 4) % kCapacity);
}

bool DeviceRouteTable::Insert(void* key, const DeviceContext* device)
{
	// The whole chain is scanned up to the first never-used slot, so an existing route for `key` is always updated
	// rather than duplicated behind a tombstone.
	Slot_* reusable = nullptr;
	const std::size_t home = Home_(key);
	for (std::size_t probe = 0; probe < kCapacity; ++probe) {
		Slot_& slot = slots_[(home + probe) % kCapacity];
		void* const current = slot.key.load();
		if (current == key) {
			slot.device.store(device);
			return true;
		}
		if (current == nullptr) {
			if (reusable == nullptr) {
				reusable = &slot;
			}
			break;
		}
		if (current == Tombstone_() && reusable == nullptr) {
			reusable = &slot;
		}
	}
	if (reusable == nullptr) {
		return false;
	}
	// The device is stored before the key, so a reader that sees the key also sees its device.
	reusable->device.store(device);
	reusable->key.store(key);
	return true;
}

void DeviceRouteTable::Remove(void* key)
{
	const std::size_t home = Home_(key);
	for (std::size_t probe = 0; probe < kCapacity; ++probe) {
		Slot_& slot = slots_[(home + probe) % kCapacity];
		void* const current = slot.key.load();
		if (current == nullptr) {
			return;
		}
		if (current == key) {
			slot.device.store(nullptr);
			slot.key.store(Tombstone_());
			return;
		}
	}
}

const DeviceContext* DeviceRouteTable::Find(const void* key) const noexcept
{
	const std::size_t home = Home_(key);
	for (std::size_t probe = 0; probe < kCapacity; ++probe) {
		const Slot_& slot = slots_[(home + probe) % kCapacity];
		void* const current = slot.key.load();
		if (current == nullptr) {
			return nullptr;
		}
		if (current == key) {
			const DeviceContext* device = slot.device.load();
			// A removal may have started between the two loads: report a miss, and the caller takes the locked path.
			return slot.key.load() == key ? device : nullptr;
		}
	}
	return nullptr;
}
} // namespace pmon::lin::vlay

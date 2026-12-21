// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>
#include <cstdint>

namespace pmon::lin::ifr {
/// API-neutral identity of one graphics context (a Vulkan device), unique within a process image.
using ContextId = uint64_t;
/// API-neutral identity of one presentable surface (a Vulkan swapchain); never reused within a process image.
using SurfaceId = uint64_t;

/** Allocates context and surface identities (both start at 1; 0 means "none"). The API core owns one instance
 * and assigns identities at creation (or first sight) so every module and the recorder agree on them. Lock-free;
 * a forked child keeps counting where the parent stopped, which keeps identities unique per process image. */
class IdentityAllocator
{
public:
	/// Next context identity.
	[[nodiscard]] ContextId NextContext() { return nextContext_.fetch_add(1, std::memory_order_relaxed); }
	/// Next surface identity.
	[[nodiscard]] SurfaceId NextSurface() { return nextSurface_.fetch_add(1, std::memory_order_relaxed); }
private:
	/// Next ContextId.
	std::atomic<ContextId> nextContext_{1};
	/// Next SurfaceId.
	std::atomic<SurfaceId> nextSurface_{1};
};
} // namespace pmon::lin::ifr

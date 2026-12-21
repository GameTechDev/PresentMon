// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <functional>
#include <optional>

namespace pmon::lin::ipc {
class RawEventDispatcher;
}

namespace pmon::lin::msr {
/// One accepted present of the presenter workload, independent of the graphics API that produced it.
struct PresentSample
{
	/// Producing process.
	uint32_t pid = 0;
	/// Producer-assigned surface id.
	uint64_t surfaceId = 0;
	/// 1-based present serial of the surface (counts failed presents too); keys correlated providers to this present.
	uint64_t serial = 0;
	/// Native swapchain handle value (CSV SwapChainAddress).
	uint64_t swapchainHandle = 0;
	/// CLOCK_MONOTONIC ns bracketing the downstream present call.
	int64_t startNs = 0;
	int64_t endNs = 0;
};

/** Present events and presenter selection the coordinator consumes. Implemented by the recorder's Frame channel
 * handler; the coordinator never sees transports or graphics APIs. Handlers are called on the source's thread
 * and must not block. */
class IPresentSource
{
public:
	virtual ~IPresentSource() = default;
	/// Pid of the locked presenter workload; empty until one is selected.
	[[nodiscard]] virtual std::optional<int> LockedPresenterPid() const = 0;
	/// Called with the pid each time a presenter is locked (empty function clears; returns after any in-flight
	/// call, so the caller must not hold a lock the handler takes).
	virtual void SetLockedPidHandler(std::function<void(int)> handler) = 0;
	/// Called for every accepted present (empty function clears; returns after any in-flight call).
	virtual void SetPresentHandler(std::function<void(const PresentSample&)> handler) = 0;
	/// Frame channel dispatcher that providers register their own record types on (thread-safe), or null when the
	/// source has none. Handlers run on the source's thread.
	[[nodiscard]] virtual ipc::RawEventDispatcher* FrameEvents() { return nullptr; }
};
} // namespace pmon::lin::msr

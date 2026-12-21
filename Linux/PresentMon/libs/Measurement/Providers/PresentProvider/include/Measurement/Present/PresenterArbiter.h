// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/Present/PresentProto.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace pmon::lin::msr::present {
/// How the current presenter was selected.
enum class PresenterLockMode : uint8_t
{
	None,
	/// Direct mode: the first process that created a graphics context.
	ContextObserved,
	/// Present-based mode (Steam): the first non-denylisted process with a successful present.
	FirstPresent,
};

/// Stable token (`none`, `context_observed`, `first_present`).
[[nodiscard]] const char* PresenterLockModeToken(PresenterLockMode mode);

/// Arbiter counters (recorder lifetime).
struct PresenterArbiterStats
{
	/// Mode of the most recent lock.
	PresenterLockMode lockMode = PresenterLockMode::None;
	/// Locks taken (one per workload episode in Steam mode).
	uint64_t locks = 0;
	/// Contexts that were considered for a direct-mode lock.
	uint64_t contextActivations = 0;
	/// Presents from denylisted processes while waiting for a present-based lock.
	uint64_t denylistedPresents = 0;
};

/** Chooses the presenter workload among every process that loads a graphics injection runtime.
 *
 * - Direct mode (default): the first process that reports a graphics context locks; later processes keep
 *   reporting, but the lock stays (presents of every process are measured, as before the shared IPC).
 * - Present-based mode (`--steam`): context reports are ignored; the first successful present with a nonzero
 *   swapchain from a process whose comm is not a Steam/driver helper locks, and only that pid is measured.
 *
 * Thread-safe; decisions run on the IPC I/O thread, configuration on the session thread. */
class PresenterArbiter
{
public:
	/// Reads `/proc/<pid>/comm` (empty when unreadable); injectable for tests.
	using CommReader = std::function<std::string(int pid)>;

	/// Creates an unlocked arbiter in direct mode.
	explicit PresenterArbiter(CommReader readComm = {});

	/// Switches between direct and present-based selection.
	void SetPresentBasedLock(bool enabled);
	/// Forgets the current lock (next workload episode).
	void Clear();
	/// Locked pid; empty while unlocked.
	[[nodiscard]] std::optional<int> LockedPid() const;
	/// Called with the pid whenever a lock is taken (on the deciding thread, under the handler lock; must not
	/// block). Setting waits for an in-flight call.
	void SetLockedPidHandler(std::function<void(int)> handler);

	/// A graphics context appeared in `pid`; returns true when this locked the presenter.
	bool OnContextObserved(int pid);
	/// A present arrived from `pid`; returns true when this locked the presenter.
	bool OnPresent(int pid, uint64_t swapchainHandle, PresentStatus status);
	/// True when presents of `pid` are routed to measurement.
	[[nodiscard]] bool Accepts(int pid) const;

	/// Counter snapshot.
	[[nodiscard]] PresenterArbiterStats Stats() const;
private:
	/// True (and counted, logged once per pid) when `pid` must never become the presenter.
	[[nodiscard]] bool IsDenylisted_(int pid);
	/// Counts and logs a lock, then notifies the handler.
	void RecordLock_(int pid, PresenterLockMode mode);

	/// comm lookup (production: /proc).
	CommReader readComm_;
	/// Locked pid, or -1.
	std::atomic<int> lockedPid_{-1};
	/// Present-based selection enabled.
	std::atomic<bool> presentBased_{false};
	/// See PresenterArbiterStats.
	std::atomic<PresenterLockMode> lockMode_{PresenterLockMode::None};
	std::atomic<uint64_t> locks_{0};
	std::atomic<uint64_t> contextActivations_{0};
	std::atomic<uint64_t> denylistedPresents_{0};
	/// Last denylisted pid logged (one line per helper process, not per present).
	std::atomic<int> lastDenylistedPid_{0};
	/// Guards `lockedPidHandler_`.
	mutable std::mutex handlerMutex_;
	/// Lock notification target (coordinator activation).
	std::function<void(int)> lockedPidHandler_;
};
} // namespace pmon::lin::msr::present

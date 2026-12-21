// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/Present/PresenterArbiter.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/RecorderLogEvent.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <string>
#include <utility>

namespace pmon::lin::msr::present {
using namespace util;
using log::Level;

namespace {
[[nodiscard]] std::string ReadProcComm_(const int pid)
{
	std::ifstream commFile("/proc/" + std::to_string(pid) + "/comm");
	std::string comm;
	if (!commFile || !std::getline(commFile, comm)) {
		return {};
	}
	return comm;
}
} // namespace

const char* PresenterLockModeToken(const PresenterLockMode mode)
{
	switch (mode) {
	case PresenterLockMode::ContextObserved:
		return "context_observed";
	case PresenterLockMode::FirstPresent:
		return "first_present";
	case PresenterLockMode::None:
		break;
	}
	return "none";
}

PresenterArbiter::PresenterArbiter(CommReader readComm)
	: readComm_(readComm ? std::move(readComm) : CommReader(&ReadProcComm_))
{}

void PresenterArbiter::SetPresentBasedLock(const bool enabled) { presentBased_.store(enabled); }

void PresenterArbiter::Clear() { lockedPid_.store(-1); }

std::optional<int> PresenterArbiter::LockedPid() const
{
	const int pid = lockedPid_.load();
	if (pid <= 0) {
		return std::nullopt;
	}
	return pid;
}

void PresenterArbiter::SetLockedPidHandler(std::function<void(int)> handler)
{
	const std::lock_guard lock(handlerMutex_);
	lockedPidHandler_ = std::move(handler);
}

bool PresenterArbiter::OnContextObserved(const int pid)
{
	if (pid <= 0) {
		return false;
	}
	contextActivations_.fetch_add(1, std::memory_order_relaxed);
	if (presentBased_.load()) {
		spdlog::debug("present-based workload lock: ignoring graphics context from pid={}", pid);
		return false;
	}
	int expected = -1;
	if (!lockedPid_.compare_exchange_strong(expected, pid)) {
		if (expected != pid) {
			spdlog::info("presenter stays pid={}; pid={} created a graphics context too", expected, pid);
		}
		return false;
	}
	RecordLock_(pid, PresenterLockMode::ContextObserved);
	return true;
}

bool PresenterArbiter::OnPresent(const int pid, const uint64_t swapchainHandle, const PresentStatus status)
{
	if (!presentBased_.load()) {
		return false;
	}
	// Cheap checks first: once locked, no present may touch /proc.
	if (lockedPid_.load(std::memory_order_acquire) > 0) {
		return false;
	}
	if (pid <= 0 || !PresentSucceeded(status) || swapchainHandle == 0) {
		return false;
	}
	if (IsDenylisted_(pid)) {
		return false;
	}
	int expected = -1;
	if (!lockedPid_.compare_exchange_strong(expected, pid, std::memory_order_acq_rel, std::memory_order_acquire)) {
		return false;
	}
	RecordLock_(pid, PresenterLockMode::FirstPresent);
	return true;
}

bool PresenterArbiter::Accepts(const int pid) const
{
	if (!presentBased_.load()) {
		return true;
	}
	const int locked = lockedPid_.load();
	return locked > 0 && pid == locked;
}

PresenterArbiterStats PresenterArbiter::Stats() const
{
	return {
		.lockMode = lockMode_.load(std::memory_order_relaxed),
		.locks = locks_.load(std::memory_order_relaxed),
		.contextActivations = contextActivations_.load(std::memory_order_relaxed),
		.denylistedPresents = denylistedPresents_.load(std::memory_order_relaxed),
	};
}

bool PresenterArbiter::IsDenylisted_(const int pid)
{
	// The kernel keeps at most TASK_COMM_LEN - 1 (15) characters of a name in /proc/<pid>/comm.
	static const std::array<std::string, 4> kDenied{"steam", "steamwebhelper", "vulkandriverquery", "gldriverquery"};
	const std::string comm = readComm_(pid);
	const bool denied =
		std::ranges::any_of(kDenied, [&](const std::string& name) { return comm == name.substr(0, 15); });
	if (denied) {
		denylistedPresents_.fetch_add(1, std::memory_order_relaxed);
		if (lastDenylistedPid_.exchange(pid) != pid) {
			diag::LogEvent(Level::Debug, diag::kPresenterDenylisted,
						   diag::LogFields{}.Add("pid", pid).Add("comm", comm),
						   "present-based workload lock: ignoring presents from a denylisted process");
		}
	}
	return denied;
}

void PresenterArbiter::RecordLock_(const int pid, const PresenterLockMode mode)
{
	locks_.fetch_add(1, std::memory_order_relaxed);
	lockMode_.store(mode, std::memory_order_relaxed);
	diag::LogEvent(
		Level::Info, diag::kPresenterLocked,
		diag::LogFields{}.Add("pid", pid).Add("mode", PresenterLockModeToken(mode)).Add("comm", readComm_(pid)),
		"capture recorder locked presenter pid={}", pid);
	// Called under the lock so SetLockedPidHandler waits for an in-flight call (the handler's owner may be
	// tearing down).
	const std::lock_guard lock(handlerMutex_);
	if (lockedPidHandler_) {
		lockedPidHandler_(pid);
	}
}
} // namespace pmon::lin::msr::present

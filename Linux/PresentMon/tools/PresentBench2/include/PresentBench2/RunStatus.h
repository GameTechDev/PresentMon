// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace pmon::lin::pb2 {
/// High-level run lifecycle for status / result JSON.
enum class RunState
{
	Starting,
	Running,
	Completed,
	Failed,
};

/// Snapshot of process run progress exposed via control/status.
struct RunStatus
{
	/// Process id of presentbench2.
	uint32_t pid = 0;
	/// Current lifecycle state.
	RunState state = RunState::Starting;
	/// Active WSI name (wayland/xcb).
	std::string wsi;
	/// Effective present mode of the active swapchain.
	std::string presentMode;
	/// Completed application frames.
	uint32_t appFrames = 0;
	/// Present calls completed.
	uint32_t presents = 0;
	/// Failure message when state is Failed.
	std::string error;
};

/// Serializes RunStatus to compact JSON.
[[nodiscard]] std::string RunStatusToJson(const RunStatus& s);

/// Thread-safe status board shared by the frame loop and control server.
class RunStatusBoard
{
public:
	/// Applies a mutation under the board mutex and wakes waiters.
	void Update(std::function<void(RunStatus&)> fn);

	/// Returns a copy of the current status.
	[[nodiscard]] RunStatus Get() const;

	/// Returns the current status as JSON.
	[[nodiscard]] std::string GetJson() const;

	/// Blocks until appFrames reaches appFrameId, a terminal state, or timeout.
	[[nodiscard]] bool WaitForFrame(uint32_t appFrameId, uint32_t timeoutMs);

	/// Requests cooperative quit and wakes WaitForFrame / waiters.
	void RequestQuit();

	/// Requests quit from a signal handler. Async-signal-safe: sets the atomic flag and writes one byte to the quit
	/// pipe, without taking the mutex or notifying the condition variable; waiters wake on their own timeouts.
	void RequestQuitFromSignal() noexcept;

	/// True after RequestQuit.
	[[nodiscard]] bool QuitRequested() const;

	/// Registers a self-pipe write end used to interrupt blocking waits.
	void SetQuitWriteFd(int fd);
private:
	/// Guards status_ and coordinates status waiters.
	mutable std::mutex mutex_;
	/// Wakes frame/status waiters after a status or quit change.
	std::condition_variable cv_;
	/// Current run status guarded by mutex_.
	RunStatus status_;
	/// Cooperative quit flag readable from the frame loop without taking mutex_.
	std::atomic<bool> quit_{false};
	/// Borrowed nonblocking self-pipe write descriptor owned by App.
	int quitFd_ = -1;
};
} // namespace pmon::lin::pb2

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/RunStatus.h>
#include <PresentBench2/JsonWriter.h>

#include <cerrno>
#include <chrono>
#include <unistd.h>

#include <spdlog/spdlog.h>

namespace pmon::lin::pb2 {
std::string RunStatusToJson(const RunStatus& s)
{
	const char* pStateName = "Starting";
	switch (s.state) {
	case RunState::Starting:
		pStateName = "Starting";
		break;
	case RunState::Running:
		pStateName = "Running";
		break;
	case RunState::Completed:
		pStateName = "Completed";
		break;
	case RunState::Failed:
		pStateName = "Failed";
		break;
	}

	JsonObject json;
	json.SetUInt("pid", s.pid);
	json.SetString("state", pStateName);
	json.SetString("wsi", s.wsi);
	json.SetString("presentMode", s.presentMode);
	json.SetUInt("appFrames", s.appFrames);
	json.SetUInt("presents", s.presents);
	json.SetString("error", s.error);
	json.SetBool("ok", s.state == RunState::Completed);
	return json.Str();
}

void RunStatusBoard::Update(std::function<void(RunStatus&)> fn)
{
	{
		std::lock_guard lock(mutex_);
		fn(status_);
	}
	cv_.notify_all();
}

RunStatus RunStatusBoard::Get() const
{
	std::lock_guard lock(mutex_);
	return status_;
}

std::string RunStatusBoard::GetJson() const { return RunStatusToJson(Get()); }

bool RunStatusBoard::WaitForFrame(uint32_t appFrameId, uint32_t timeoutMs)
{
	std::unique_lock lock(mutex_);
	cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] {
		const bool terminal = status_.state == RunState::Completed || status_.state == RunState::Failed || quit_.load();
		return status_.appFrames >= appFrameId || terminal;
	});
	return status_.appFrames >= appFrameId;
}

void RunStatusBoard::RequestQuit()
{
	{
		std::lock_guard lock(mutex_);
		quit_ = true;
	}
	cv_.notify_all();

	if (quitFd_ >= 0) {
		const char byte = 1;
		if (::write(quitFd_, &byte, 1) < 0 && errno != EAGAIN) {
			spdlog::warn("Failed to signal the quit pipe: errno={}", errno);
		}
	}
}

void RunStatusBoard::RequestQuitFromSignal() noexcept
{
	quit_ = true;
	if (quitFd_ >= 0) {
		const char byte = 1;
		// Nothing to report from a signal handler; a full pipe already holds a wake-up byte.
		(void)::write(quitFd_, &byte, 1);
	}
}

bool RunStatusBoard::QuitRequested() const { return quit_.load(); }

void RunStatusBoard::SetQuitWriteFd(int fd) { quitFd_ = fd; }
} // namespace pmon::lin::pb2

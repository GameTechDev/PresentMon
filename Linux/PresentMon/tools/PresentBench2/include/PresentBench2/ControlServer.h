// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <thread>

namespace pmon::lin::pb2 {
using ControlHandler = std::function<std::string(const std::string& argJson)>;

/// Parsed wait-for-frame control request with bounded blocking time.
struct WaitForFrameRequest
{
	/// One-based application frame to await.
	uint32_t appFrameId = 1;
	/// Maximum wait in milliseconds, capped to keep the control channel responsive.
	uint32_t timeoutMs = 5000;
};

/// Parses the small wait-for-frame JSON payload and caps timeoutMs at five seconds.
/// Throws when a present numeric field is malformed, out of range, or appFrameId is zero.
[[nodiscard]] WaitForFrameRequest ParseWaitForFrameRequest(const std::string& arg);

/// Stdio control server using %command / %%{payload}%% framing.
class ControlServer
{
public:
	ControlServer() = default;
	~ControlServer();

	ControlServer(const ControlServer&) = delete;
	ControlServer& operator=(const ControlServer&) = delete;

	/// Installs command handlers keyed by command name (without leading %).
	void SetHandlers(std::map<std::string, ControlHandler> handlers);
	/// Invoked when stdin reaches EOF while the server is still running.
	void SetDisconnectHandler(std::function<void()> handler);
	/// Starts the stdin reader thread.
	void StartStdio();
	/// Stops the reader thread via self-pipe interrupt and join.
	void Stop();

	/// Formats a control response payload.
	[[nodiscard]] static std::string FormatResponse(const std::string& payload);
	/// Dispatches one command line to a registered handler.
	[[nodiscard]] std::string HandleCommand(const std::string& commandLine);
private:
	/// Reads framed requests from stdin and writes responses until stopped or disconnected.
	void StdioThread_();

	/// Command handlers installed before the worker thread starts.
	std::map<std::string, ControlHandler> handlers_;
	/// Optional callback invoked when stdin closes unexpectedly.
	std::function<void()> disconnectHandler_;
	/// Cooperative stop flag shared with the stdio worker.
	std::atomic<bool> stop_{false};
	/// Worker that owns stdin polling and command dispatch.
	std::thread stdioThread_;
	/// Read end of the self-pipe used to wake the worker.
	int wakeReadFd_ = -1;
	/// Write end of the self-pipe used to wake the worker.
	int wakeWriteFd_ = -1;
};
} // namespace pmon::lin::pb2

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/ClientRuntime.h>
#include <Ipc/RecorderReactor.h>

#include <chrono>
#include <string>
#include <thread>

/// Helpers shared by the unit tests.
namespace unit_test {
/// Polls `predicate` every millisecond until it holds or `timeoutMs` passes; returns its final value.
template <class Predicate>
[[nodiscard]] bool WaitFor(Predicate predicate, const int timeoutMs = 5000)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	while (std::chrono::steady_clock::now() < deadline) {
		if (predicate()) {
			return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return predicate();
}

/// Client config that connects a Vulkan runtime to the recorder listening on `spec`.
[[nodiscard]] inline pmon::lin::ipc::ClientConfig ClientConfigFor(const std::string& spec)
{
	return pmon::lin::ipc::ClientConfig{
		.socketSpec = spec,
		.api = pmon::lin::ipc::GraphicsApi::Vulkan,
		.build = pmon::lin::ipc::LocalBuildIdentity(),
	};
}

/// Client config that connects a Vulkan runtime to the recorder `reactor` listens on.
[[nodiscard]] inline pmon::lin::ipc::ClientConfig ClientConfigFor(const pmon::lin::ipc::RecorderReactor& reactor)
{
	return ClientConfigFor(reactor.SocketSpec());
}
} // namespace unit_test

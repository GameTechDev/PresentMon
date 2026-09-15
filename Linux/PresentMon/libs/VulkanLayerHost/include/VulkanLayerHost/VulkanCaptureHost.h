// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::vkp {
/// Optional layer log env forwarded to captured child processes.
struct VulkanLayerLogEnviron
{
	std::string destination;
	std::string level;
};

/// PresentMon-process side: Vulkan layer IPC listener, workload lock, and layer env for children.
class VulkanCaptureHost
{
public:
	VulkanCaptureHost();
	~VulkanCaptureHost();

	VulkanCaptureHost(const VulkanCaptureHost&) = delete;
	VulkanCaptureHost& operator=(const VulkanCaptureHost&) = delete;

	void StartIpc();
	void StopIpc();
	[[nodiscard]] std::string_view SocketSpec() const;
	[[nodiscard]] std::optional<int> LockedPresenterPid() const;
	/// When enabled, lock on first qualifying present (comm blocklist); ignore target activation.
	void SetPresentBasedWorkloadLock(bool enabled);
	void ClearWorkloadLock();
	void SetLockedPidHandler(std::function<void(int)> handler);
	void SetIngestHandler(std::function<void(const VulkanCaptureIpcMessage&)> handler);
	[[nodiscard]] std::vector<std::string> BuildLayerEnvironExtra(std::string_view layerDir,
																  const VulkanLayerLogEnviron* layerLog) const;
	void InjectIpcMessageForUnitTest(const VulkanCaptureIpcMessage& message);
private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
} // namespace pmon::lin::vkp

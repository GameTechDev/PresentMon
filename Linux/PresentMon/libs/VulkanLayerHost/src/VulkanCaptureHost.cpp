// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerHost/VulkanCaptureHost.h>

#include <VulkanLayerHost/VulkanEventTransport.h>
#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogLevel.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace pmon::lin::vkp {
namespace util = pmon::lin::util;

namespace {
constexpr int kIpcPollTimeoutMs = 500;
inline constexpr const char* kLayerName = "VK_LAYER_PMON_present";

[[nodiscard]] int IpcPollTimeoutMs_()
{
	if (const char* fast = std::getenv("PMON_TEST_ALLOW_EMPTY_CAPTURE");
		fast != nullptr && fast[0] != '\0' && fast[0] != '0') {
		return 1;
	}
	return kIpcPollTimeoutMs;
}

[[nodiscard]] std::string BuildPrependedListEnv(const char* const name, const std::string_view requiredEntry)
{
	std::string result{name};
	result += '=';
	result += requiredEntry;
	const char* existing = std::getenv(name);
	if (existing == nullptr || existing[0] == '\0') {
		return result;
	}

	const std::string_view existingList(existing);
	std::size_t start = 0;
	while (start <= existingList.size()) {
		const std::size_t delimiter = existingList.find(':', start);
		const std::string_view entry = existingList.substr(
			start, delimiter == std::string_view::npos ? std::string_view::npos : delimiter - start);
		if (entry != requiredEntry) {
			result += ':';
			result += entry;
		}
		if (delimiter == std::string_view::npos) {
			break;
		}
		start = delimiter + 1;
	}
	return result;
}
} // namespace

struct VulkanCaptureHost::Impl
{
	mutable std::mutex ipcMutex_;
	std::string socketSpec_;
	std::function<void(int)> lockedPidHandler_;
	std::function<void(const VulkanCaptureIpcMessage&)> ingestHandler_;
	std::atomic<int> presenterPid_{-1};
	std::atomic<bool> presentBasedWorkloadLock_{false};
	std::atomic<bool> loggedFirstDispatchedPresent_{false};
	std::atomic<bool> loggedMissingIngestHandler_{false};
	std::atomic<bool> stopIpc_{false};
	std::thread ipcThread_;
	std::optional<VulkanEventListener> listener_;

	[[nodiscard]] static bool IsLockOnDenylistedComm_(const int pid)
	{
		if (pid <= 0) {
			return true;
		}
		std::ifstream commFile("/proc/" + std::to_string(pid) + "/comm");
		std::string comm;
		if (!commFile || !std::getline(commFile, comm)) {
			return false;
		}
		return comm == "steam" || comm == "steamwebhelper" || comm == "vulkandriverquery" || comm == "gldriverquery";
	}

	void NotifyLockedPid_(const int pid)
	{
		std::function<void(int)> handler;
		{
			std::lock_guard lock(ipcMutex_);
			handler = lockedPidHandler_;
		}
		if (handler) {
			handler(pid);
		}
	}

	bool TryLockOnPresent_(const VulkanCaptureIpcMessage& message)
	{
		if (!presentBasedWorkloadLock_.load()) {
			return false;
		}
		const int pid = static_cast<int>(message.pid);
		if (pid <= 0 || IsLockOnDenylistedComm_(pid)) {
			return false;
		}
		if (!VkPresentSucceeded(message.vkResult)) {
			return false;
		}
		if (message.swapchainHandle == 0) {
			return false;
		}
		int expectedLockedPid = -1;
		if (!presenterPid_.compare_exchange_strong(expectedLockedPid, pid, std::memory_order_acq_rel,
												   std::memory_order_acquire)) {
			return false;
		}
		spdlog::info("present-based workload lock: locked presenter pid={} on first qualifying present", pid);
		NotifyLockedPid_(pid);
		return true;
	}

	bool DispatchIngest_(const VulkanCaptureIpcMessage& message)
	{
		std::function<void(const VulkanCaptureIpcMessage&)> handler;
		{
			std::lock_guard lock(ipcMutex_);
			handler = ingestHandler_;
		}
		if (handler) {
			handler(message);
			return true;
		}
		return false;
	}

	bool ShouldIngestPresent_(const VulkanCaptureIpcMessage& message) const
	{
		if (!presentBasedWorkloadLock_.load()) {
			return true;
		}
		const int locked = presenterPid_.load();
		if (locked <= 0) {
			return false;
		}
		return static_cast<int>(message.pid) == locked;
	}

	void HandleIpcMessage_(const VulkanCaptureIpcMessage& message)
	{
		if (message.messageType == static_cast<uint32_t>(CaptureIpcMessageType::TargetActivation)) {
			const int pid = static_cast<int>(message.pid);
			if (pid <= 0) {
				return;
			}
			if (presentBasedWorkloadLock_.load()) {
				spdlog::debug("present-based workload lock: ignoring target activation from pid={}", pid);
				return;
			}
			const int previous = presenterPid_.load();
			if (previous > 0 && previous != pid) {
				spdlog::warn("presenter pid changed {} -> {} (unsupported; keeping first pid)", previous, pid);
				return;
			}
			if (previous != pid) {
				presenterPid_.store(pid);
				spdlog::info("Vulkan capture target activated pid={}", pid);
				NotifyLockedPid_(pid);
			}
			return;
		}
		if (message.messageType == static_cast<uint32_t>(CaptureIpcMessageType::Present)) {
			(void)TryLockOnPresent_(message);
			if (ShouldIngestPresent_(message)) {
				if (DispatchIngest_(message)) {
					if (!loggedFirstDispatchedPresent_.exchange(true)) {
						spdlog::info("Vulkan capture host: first Present ingested pid={} swapchain=0x{:x} result={}",
									 message.pid, message.swapchainHandle, message.vkResult);
					}
				} else if (!loggedMissingIngestHandler_.exchange(true)) {
					spdlog::warn("Vulkan capture host: Present received before ingest handler was ready pid={}",
								 message.pid);
				}
			}
		}
	}

	void IpcThreadMain_()
	{
		spdlog::info("Vulkan capture host IPC thread running");

		while (!stopIpc_) {
			VulkanEventListener* listener = nullptr;
			{
				std::lock_guard lock(ipcMutex_);
				listener = listener_ ? &*listener_ : nullptr;
			}
			if (listener == nullptr) {
				break;
			}
			listener->AcceptNewClients();

			std::vector<pollfd> pollSet;
			listener->AppendPollFds(pollSet);
			if (pollSet.empty()) {
				usleep(10'000);
				continue;
			}
			const int pollResult = poll(pollSet.data(), static_cast<nfds_t>(pollSet.size()), IpcPollTimeoutMs_());
			if (pollResult <= 0) {
				continue;
			}
			for (const auto& pfd : pollSet) {
				if ((pfd.revents & POLLIN) == 0) {
					continue;
				}
				if (pfd.fd == listener->ListenFd()) {
					listener->AcceptNewClients();
					continue;
				}
				VulkanCaptureIpcMessage message{};
				const ssize_t n = recv(pfd.fd, &message, sizeof(message), MSG_DONTWAIT);
				if (n != static_cast<ssize_t>(sizeof(message))) {
					continue;
				}
				if (message.version != kVulkanCaptureIpcVersion) {
					spdlog::debug("Vulkan IPC: ignored message with version {}", message.version);
					continue;
				}
				HandleIpcMessage_(message);
			}
		}
	}
};

VulkanCaptureHost::VulkanCaptureHost()
	: impl_(std::make_unique<Impl>())
{}

VulkanCaptureHost::~VulkanCaptureHost() { StopIpc(); }

void VulkanCaptureHost::StartIpc()
{
	std::lock_guard lock(impl_->ipcMutex_);
	if (impl_->ipcThread_.joinable()) {
		return;
	}
	std::string errorMessage;
	auto listenerOpt = VulkanEventListener::Create(errorMessage);
	if (!listenerOpt) {
		spdlog::error("Vulkan capture host IPC: {}", errorMessage);
		return;
	}
	impl_->listener_ = std::move(*listenerOpt);
	impl_->socketSpec_ = impl_->listener_->SocketSpec();
	impl_->stopIpc_ = false;
	impl_->ipcThread_ = std::thread([this] { impl_->IpcThreadMain_(); });
}

void VulkanCaptureHost::StopIpc()
{
	impl_->stopIpc_ = true;
	if (impl_->ipcThread_.joinable()) {
		impl_->ipcThread_.join();
	}
	std::lock_guard lock(impl_->ipcMutex_);
	if (impl_->listener_) {
		impl_->listener_->Close();
		impl_->listener_.reset();
	}
	impl_->socketSpec_.clear();
}

std::string_view VulkanCaptureHost::SocketSpec() const
{
	std::lock_guard lock(impl_->ipcMutex_);
	return impl_->socketSpec_;
}

std::optional<int> VulkanCaptureHost::LockedPresenterPid() const
{
	const int pid = impl_->presenterPid_.load();
	if (pid <= 0) {
		return std::nullopt;
	}
	return pid;
}
void VulkanCaptureHost::SetPresentBasedWorkloadLock(const bool enabled)
{
	impl_->presentBasedWorkloadLock_.store(enabled);
}

void VulkanCaptureHost::ClearWorkloadLock() { impl_->presenterPid_.store(-1); }

void VulkanCaptureHost::SetLockedPidHandler(std::function<void(int)> handler)
{
	std::lock_guard lock(impl_->ipcMutex_);
	impl_->lockedPidHandler_ = std::move(handler);
}

void VulkanCaptureHost::SetIngestHandler(std::function<void(const VulkanCaptureIpcMessage&)> handler)
{
	std::lock_guard lock(impl_->ipcMutex_);
	impl_->ingestHandler_ = std::move(handler);
}

std::vector<std::string> VulkanCaptureHost::BuildLayerEnvironExtra(const std::string_view layerDir,
																   const VulkanLayerLogEnviron* layerLog) const
{
	const std::string dir(layerDir);
	const std::string socketSpec(SocketSpec());
	if (dir.empty() || socketSpec.empty()) {
		return {};
	}
	std::vector<std::string> extra{
		BuildPrependedListEnv("VK_LAYER_PATH", dir),		 BuildPrependedListEnv("VK_ADD_LAYER_PATH", dir),
		BuildPrependedListEnv("LD_LIBRARY_PATH", dir),		 BuildPrependedListEnv("VK_INSTANCE_LAYERS", kLayerName),
		std::string{kPmonEventSocketEnv} + "=" + socketSpec,
	};
	if (layerLog != nullptr) {
		if (!util::log::LogDestinationDisabled(layerLog->destination)) {
			extra.emplace_back(std::string{kPmonLayerLogEnv} + "=" + layerLog->destination);
			extra.emplace_back(std::string{kPmonLayerLogLevelEnv} + "=" + layerLog->level);
			if (util::log::ParseLogDestination(layerLog->destination) == util::log::LogDestination::Stderr &&
				util::log::ShouldUseAnsiColorsForFd(STDERR_FILENO)) {
				extra.emplace_back("FORCE_COLOR=1");
			}
		}
	}
	return extra;
}

void VulkanCaptureHost::InjectIpcMessageForUnitTest(const VulkanCaptureIpcMessage& message)
{
	impl_->HandleIpcMessage_(message);
}
} // namespace pmon::lin::vkp

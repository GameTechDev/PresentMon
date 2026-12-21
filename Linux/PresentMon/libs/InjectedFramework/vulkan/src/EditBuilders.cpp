// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/EditBuilders.h>

#include <algorithm>
#include <format>
#include <utility>

namespace pmon::lin::vlay {
namespace rn = std::ranges;

namespace {
constexpr const char* kKindDeviceExtension = "device_extension";
constexpr const char* kKindSwapchainUsage = "swapchain_usage";
/// Usage every surface's supportedUsageFlags must include (VkSurfaceCapabilitiesKHR spec).
constexpr VkImageUsageFlags kGuaranteedSwapchainUsage_ = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
} // namespace

const char* EditStatusToken(const EditStatus status)
{
	switch (status) {
	case EditStatus::Applied:
		return "applied";
	case EditStatus::AlreadyRequested:
		return "already_requested";
	case EditStatus::Conflict:
		return "conflict";
	}
	return "unknown";
}

DeviceCreateBuilder::DeviceCreateBuilder(const VkDeviceCreateInfo& appInfo,
										 std::optional<std::vector<std::string>> supportedExtensions)
	: appInfo_(appInfo)
	, supported_(std::move(supportedExtensions))
{}

bool DeviceCreateBuilder::IsExtensionEnabled(const std::string& name) const
{
	for (uint32_t i = 0; i < appInfo_.enabledExtensionCount; ++i) {
		if (appInfo_.ppEnabledExtensionNames[i] == name) {
			return true;
		}
	}
	return rn::contains(added_, name);
}

EditStatus DeviceCreateBuilder::RequireExtension(const std::string& requester, const std::string& name)
{
	EditRecord record{.requester = requester, .kind = kKindDeviceExtension, .value = name};
	if (IsExtensionEnabled(name)) {
		record.status = EditStatus::AlreadyRequested;
	} else if (supported_ && !rn::contains(*supported_, name)) {
		record.status = EditStatus::Conflict;
		record.reason = "extension not exposed by the physical device";
	} else {
		added_.push_back(name);
		record.status = EditStatus::Applied;
	}
	records_.push_back(record);
	return record.status;
}

VkDeviceCreateInfo DeviceCreateBuilder::BuildCreateInfo()
{
	if (added_.empty()) {
		return appInfo_;
	}
	mergedNames_.assign(appInfo_.ppEnabledExtensionNames,
						appInfo_.ppEnabledExtensionNames + appInfo_.enabledExtensionCount);
	for (const std::string& name : added_) {
		mergedNames_.push_back(name.c_str());
	}
	VkDeviceCreateInfo info = appInfo_;
	info.enabledExtensionCount = (uint32_t)mergedNames_.size();
	info.ppEnabledExtensionNames = mergedNames_.data();
	return info;
}

std::vector<std::string> DeviceCreateBuilder::EnabledExtensions() const
{
	std::vector<std::string> names(appInfo_.ppEnabledExtensionNames,
								   appInfo_.ppEnabledExtensionNames + appInfo_.enabledExtensionCount);
	names.insert(names.end(), added_.begin(), added_.end());
	return names;
}

DeviceCreateEdit::DeviceCreateEdit(DeviceCreateBuilder& builder, const std::string& requester)
	: builder_(builder)
	, requester_(requester)
{}

bool DeviceCreateEdit::RequireExtension(const std::string& name)
{
	return builder_.RequireExtension(requester_, name) != EditStatus::Conflict;
}

bool DeviceCreateEdit::IsExtensionEnabled(const std::string& name) const { return builder_.IsExtensionEnabled(name); }

const VkDeviceCreateInfo& DeviceCreateEdit::AppInfo() const { return builder_.AppInfo(); }

SwapchainCreateBuilder::SwapchainCreateBuilder(const VkSwapchainCreateInfoKHR& appInfo,
											   const std::optional<VkImageUsageFlags> supportedUsage)
	: info_(appInfo)
	, supported_(supportedUsage)
{}

EditStatus SwapchainCreateBuilder::AddUsage(const std::string& requester, const VkImageUsageFlags usage)
{
	EditRecord record{.requester = requester, .kind = kKindSwapchainUsage, .value = std::format("0x{:x}", usage)};
	if ((info_.imageUsage & usage) == usage) {
		record.status = EditStatus::AlreadyRequested;
	} else if (supported_ && (usage & ~*supported_) != 0) {
		record.status = EditStatus::Conflict;
		record.reason = std::format("surface supports usage 0x{:x} only", *supported_);
	} else if (!supported_ && (usage & ~kGuaranteedSwapchainUsage_) != 0) {
		record.status = EditStatus::Conflict;
		record.reason = "surface capabilities unavailable";
	} else {
		info_.imageUsage |= usage;
		record.status = EditStatus::Applied;
	}
	records_.push_back(record);
	return record.status;
}

SwapchainCreateEdit::SwapchainCreateEdit(SwapchainCreateBuilder& builder, const std::string& requester)
	: builder_(builder)
	, requester_(requester)
{}

bool SwapchainCreateEdit::AddUsage(const VkImageUsageFlags usage)
{
	return builder_.AddUsage(requester_, usage) != EditStatus::Conflict;
}

const VkSwapchainCreateInfoKHR& SwapchainCreateEdit::Info() const { return builder_.Info(); }
} // namespace pmon::lin::vlay

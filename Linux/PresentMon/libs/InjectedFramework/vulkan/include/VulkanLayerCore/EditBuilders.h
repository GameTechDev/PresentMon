// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::vlay {
/// Outcome of one adapter's edit request.
enum class EditStatus : uint8_t
{
	/// The request changed the downstream structure.
	Applied,
	/// The application or an earlier adapter already asked for the same thing; nothing changed.
	AlreadyRequested,
	/// The request cannot be honored (unsupported by the implementation); nothing changed.
	Conflict,
};

/// Stable lowercase token for `status` (log fields and describe output).
[[nodiscard]] const char* EditStatusToken(EditStatus status);

/// One attributed edit request, kept so the core can log `edit.applied` / `edit.conflict`.
struct EditRecord
{
	/// Name of the adapter that asked.
	std::string requester{};
	/// Edit kind token, e.g. "device_extension" or "swapchain_usage".
	std::string kind{};
	/// Requested value as text (extension name, hex usage bits).
	std::string value{};
	/// What happened to the request.
	EditStatus status = EditStatus::Applied;
	/// Why a request conflicted (empty otherwise).
	std::string reason{};
};

/// Core-owned accumulator for vkCreateDevice edits. Deduplicates extension requests against the application's
/// list and earlier requests and refuses extensions the physical device does not expose, so one adapter can
/// never make device creation fail for everyone.
class DeviceCreateBuilder
{
public:
	/// `supportedExtensions` empty means the supported set is unknown (every request is accepted).
	DeviceCreateBuilder(const VkDeviceCreateInfo& appInfo, std::optional<std::vector<std::string>> supportedExtensions);
	DeviceCreateBuilder(const DeviceCreateBuilder&) = delete;
	DeviceCreateBuilder& operator=(const DeviceCreateBuilder&) = delete;

	/// Requests device extension `name` on behalf of `requester`.
	EditStatus RequireExtension(const std::string& requester, const std::string& name);
	/// True when `name` is in the application's list or was added by an edit.
	[[nodiscard]] bool IsExtensionEnabled(const std::string& name) const;
	/// Application create info as passed to the layer.
	[[nodiscard]] const VkDeviceCreateInfo& AppInfo() const { return appInfo_; }
	/// Create info to hand downstream: the application's info with the merged extension list. The result borrows
	/// this builder's storage and must not outlive it.
	[[nodiscard]] VkDeviceCreateInfo BuildCreateInfo();
	/// Every enabled extension: the application's list followed by edits.
	[[nodiscard]] std::vector<std::string> EnabledExtensions() const;
	/// Every request in arrival order.
	[[nodiscard]] const std::vector<EditRecord>& Records() const { return records_; }
private:
	/// Application create info (its pointers stay owned by the application for the duration of the call).
	VkDeviceCreateInfo appInfo_;
	/// Extensions the physical device exposes; empty when unknown.
	std::optional<std::vector<std::string>> supported_;
	/// Extensions added by edits, in request order (never duplicates the application's list).
	std::vector<std::string> added_;
	/// Pointer array backing BuildCreateInfo (application names followed by `added_`).
	std::vector<const char*> mergedNames_;
	/// Every request in arrival order.
	std::vector<EditRecord> records_;
};

/// Adapter-facing view of a DeviceCreateBuilder bound to the requesting adapter's name.
class DeviceCreateEdit
{
public:
	/// Binds `builder` for one adapter; both references must outlive the view (the core's fan-out scope).
	DeviceCreateEdit(DeviceCreateBuilder& builder, const std::string& requester);

	/// Requests device extension `name`; false when the device does not expose it (logged as a conflict).
	bool RequireExtension(const std::string& name);
	/// True when `name` is enabled by the application or an earlier edit.
	[[nodiscard]] bool IsExtensionEnabled(const std::string& name) const;
	/// Application create info as passed to the layer (read-only).
	[[nodiscard]] const VkDeviceCreateInfo& AppInfo() const;
private:
	/// Shared accumulator.
	DeviceCreateBuilder& builder_;
	/// Adapter name recorded with each request.
	const std::string& requester_;
};

/// Core-owned accumulator for vkCreateSwapchainKHR edits. Usage bits are additive; bits outside the surface's
/// supported usage are refused instead of failing swapchain creation.
class SwapchainCreateBuilder
{
public:
	/// `supportedUsage` empty means the surface capabilities are unknown: only usage every surface supports
	/// (COLOR_ATTACHMENT, guaranteed by the spec) is accepted then.
	SwapchainCreateBuilder(const VkSwapchainCreateInfoKHR& appInfo, std::optional<VkImageUsageFlags> supportedUsage);
	SwapchainCreateBuilder(const SwapchainCreateBuilder&) = delete;
	SwapchainCreateBuilder& operator=(const SwapchainCreateBuilder&) = delete;

	/// Adds `usage` to the image usage on behalf of `requester`.
	EditStatus AddUsage(const std::string& requester, VkImageUsageFlags usage);
	/// Effective create info (application info plus applied edits).
	[[nodiscard]] const VkSwapchainCreateInfoKHR& Info() const { return info_; }
	/// Every request in arrival order.
	[[nodiscard]] const std::vector<EditRecord>& Records() const { return records_; }
private:
	/// Effective create info.
	VkSwapchainCreateInfoKHR info_;
	/// Surface `supportedUsageFlags`; empty when unknown.
	std::optional<VkImageUsageFlags> supported_;
	/// Every request in arrival order.
	std::vector<EditRecord> records_;
};

/// Adapter-facing view of a SwapchainCreateBuilder bound to the requesting adapter's name.
class SwapchainCreateEdit
{
public:
	/// Binds `builder` for one adapter; both references must outlive the view (the core's fan-out scope).
	SwapchainCreateEdit(SwapchainCreateBuilder& builder, const std::string& requester);

	/// Adds image usage bits; false when the surface does not support them (logged as a conflict).
	bool AddUsage(VkImageUsageFlags usage);
	/// Effective create info so far (application info plus earlier edits); read-only.
	[[nodiscard]] const VkSwapchainCreateInfoKHR& Info() const;
private:
	/// Shared accumulator.
	SwapchainCreateBuilder& builder_;
	/// Adapter name recorded with each request.
	const std::string& requester_;
};
} // namespace pmon::lin::vlay

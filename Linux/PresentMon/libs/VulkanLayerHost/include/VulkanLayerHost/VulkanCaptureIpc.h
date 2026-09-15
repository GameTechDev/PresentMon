// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::vkp {
inline constexpr uint32_t kVulkanCaptureIpcVersion = 5;

inline constexpr const char* kPmonEventSocketEnv = "PMON_EVENT_SOCKET";
inline constexpr const char* kPmonAbstractSocketPrefix = "pmon/";
inline constexpr const char* kPmonLayerLogEnv = "PMON_LAYER_LOG";
inline constexpr const char* kPmonLayerLogLevelEnv = "PMON_LAYER_LOG_LEVEL";

enum class CaptureIpcMessageType : uint32_t
{
	Present = 1,
	TargetActivation = 2,
};

/// Unified SEQPACKET wire record (layer telemetry samples and control messages).
struct VulkanCaptureIpcMessage
{
	uint32_t version = kVulkanCaptureIpcVersion;
	uint32_t messageType = static_cast<uint32_t>(CaptureIpcMessageType::Present);
	uint32_t pid = 0;
	uint32_t tid = 0;
	uint64_t presentStartNs = 0;
	uint64_t presentEndNs = 0;
	uint64_t queueHandle = 0;
	uint64_t swapchainHandle = 0;
	uint32_t imageIndex = 0;
	int32_t vkResult = 0;
};

[[nodiscard]] inline VulkanCaptureIpcMessage MakeCaptureIpcPresentMessage(
	const uint32_t pid, const uint32_t tid, const uint64_t presentStartNs, const uint64_t presentEndNs,
	const uint64_t queueHandle, const uint64_t swapchainHandle, const uint32_t imageIndex, const int32_t vkResult)
{
	VulkanCaptureIpcMessage msg{};
	msg.version = kVulkanCaptureIpcVersion;
	msg.messageType = static_cast<uint32_t>(CaptureIpcMessageType::Present);
	msg.pid = pid;
	msg.tid = tid;
	msg.presentStartNs = presentStartNs;
	msg.presentEndNs = presentEndNs;
	msg.queueHandle = queueHandle;
	msg.swapchainHandle = swapchainHandle;
	msg.imageIndex = imageIndex;
	msg.vkResult = vkResult;
	return msg;
}

[[nodiscard]] inline VulkanCaptureIpcMessage MakeCaptureIpcTargetActivationMessage(const uint32_t pid,
																				   const uint64_t monotonicNs)
{
	VulkanCaptureIpcMessage msg{};
	msg.version = kVulkanCaptureIpcVersion;
	msg.messageType = static_cast<uint32_t>(CaptureIpcMessageType::TargetActivation);
	msg.pid = pid;
	msg.presentStartNs = monotonicNs;
	return msg;
}

inline constexpr int32_t kVkSuboptimalKhr = 1000001003;

[[nodiscard]] inline bool VkPresentSucceeded(const int32_t vkResult)
{
	return vkResult >= 0 || vkResult == kVkSuboptimalKhr;
}
} // namespace pmon::lin::vkp

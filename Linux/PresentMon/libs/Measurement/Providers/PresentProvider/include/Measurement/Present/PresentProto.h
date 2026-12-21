// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/RawEvent.h>
#include <Ipc/Wire.h>

#include <cstdint>

namespace pmon::lin::msr::present {
// Frame channel raw events produced by every graphics injection runtime's present module (range 0x01xx). The
// payloads are API-neutral: handles are opaque 64-bit values and results are classified by the producer.

/// A graphics context (Vulkan device) was created.
inline constexpr uint16_t kContextObserved = 0x0101;
/// A presentable surface (Vulkan swapchain) was created.
inline constexpr uint16_t kSurfaceObserved = 0x0102;
/// A presentable surface is being destroyed.
inline constexpr uint16_t kSurfaceDestroyed = 0x0103;
/// One present of one surface.
inline constexpr uint16_t kPresentObserved = 0x0104;

/// Producer-side classification of a present result.
enum class PresentStatus : uint8_t
{
	/// The image was queued for presentation.
	Presented = 0,
	/// Queued, but the surface no longer matches exactly (Vulkan VK_SUBOPTIMAL_KHR).
	Suboptimal = 1,
	/// Not queued (error result).
	Failed = 2,
};

/// True when the image reached the presentation engine.
[[nodiscard]] constexpr bool PresentSucceeded(const PresentStatus status)
{
	return status == PresentStatus::Presented || status == PresentStatus::Suboptimal;
}

/// A graphics context was created in the producing process.
struct ContextObserved
{
	/// Producer-assigned context id (unique per process image).
	uint64_t contextId = 0;
	/// Native handle value (diagnostics only).
	uint64_t handle = 0;
	/// Adapter name, truncated.
	ipc::BoundedString<64> deviceName;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(contextId, handle, deviceName);
	}
};

/// A presentable surface was created.
struct SurfaceObserved
{
	/// Producer-assigned surface id (never reused within a process image).
	uint64_t surfaceId = 0;
	/// Context the surface belongs to.
	uint64_t contextId = 0;
	/// Native swapchain handle value (stable CSV column value).
	uint64_t swapchainHandle = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	/// Native pixel format value.
	uint32_t format = 0;
	/// Images in the surface's chain.
	uint32_t imageCount = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(surfaceId, contextId, swapchainHandle, width, height, format, imageCount);
	}
};

/// A presentable surface is being destroyed.
struct SurfaceDestroyed
{
	uint64_t surfaceId = 0;
	uint64_t swapchainHandle = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(surfaceId, swapchainHandle);
	}
};

/// One present of one surface; times bracket the downstream present call (CLOCK_MONOTONIC ns).
struct PresentObserved
{
	uint64_t surfaceId = 0;
	/// 1-based present serial of the surface (counts failed presents too).
	uint64_t serial = 0;
	int64_t startNs = 0;
	int64_t endNs = 0;
	/// Native queue and swapchain handle values.
	uint64_t queueHandle = 0;
	uint64_t swapchainHandle = 0;
	uint32_t imageIndex = 0;
	/// Native result code (diagnostics only; consumers use `status`).
	int32_t apiResult = 0;
	PresentStatus status = PresentStatus::Presented;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(surfaceId, serial, startNs, endNs, queueHandle, swapchainHandle, imageIndex, apiResult, status);
	}
};
} // namespace pmon::lin::msr::present

namespace pmon::lin::ipc {
template <>
struct RawEventTraits<msr::present::ContextObserved>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = msr::present::kContextObserved;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};
template <>
struct RawEventTraits<msr::present::SurfaceObserved>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = msr::present::kSurfaceObserved;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};
template <>
struct RawEventTraits<msr::present::SurfaceDestroyed>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = msr::present::kSurfaceDestroyed;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};
template <>
struct RawEventTraits<msr::present::PresentObserved>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = msr::present::kPresentObserved;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};
} // namespace pmon::lin::ipc

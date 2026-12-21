// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/LongText.h>
#include <Ipc/Wire.h>

#include <cstdint>

namespace pmon::lin::ipc {
// Inspection channel records (range 0x08xx). The recorder posts one request at a time; the injected framework runtime arms it at the
// next present it starts, and every module answers for that same surface and present serial.

/// Recorder to injected framework (latest-state mailbox): InspectRequest.
inline constexpr uint16_t kInspectRequest = 0x0801;
/// injected framework to recorder: InspectArmed (the present the request was armed at).
inline constexpr uint16_t kInspectArmed = 0x0802;
/// injected framework to recorder: InspectPart (one JSON section or the reason it is unavailable).
inline constexpr uint16_t kInspectPart = 0x0803;
/// injected framework to recorder: InspectSurface, carrying a sealed memfd with the pixels (SCM_RIGHTS).
inline constexpr uint16_t kInspectSurface = 0x0804;

/// Section bits of an inspection request and the section an answer belongs to.
enum class InspectSection : uint32_t
{
	/// Semantic UI tree of the overlay frame rendered for the armed present.
	UiTree = 1u << 0,
	/// Overlay graph-buffer view and rendered identity.
	Metrics = 1u << 1,
	/// Application image before any augmentation.
	SurfaceSwapchain = 1u << 2,
	/// Augmentation only, rendered onto a transparent offscreen target.
	SurfaceOverlay = 1u << 3,
	/// Final presented image.
	SurfaceComposed = 1u << 4,
};
/// Every surface section bit.
inline constexpr uint32_t kInspectSurfaceSections = (uint32_t)InspectSection::SurfaceSwapchain |
													(uint32_t)InspectSection::SurfaceOverlay |
													(uint32_t)InspectSection::SurfaceComposed;

/// Stable token (`ui_tree`, `metrics`, `target`, `overlay`, `composed`; `unknown` otherwise).
[[nodiscard]] const char* InspectSectionToken(InspectSection section);

/// Recorder to injected framework: inspect the next present.
struct InspectRequest
{
	/// Correlates every answer (non-zero).
	uint64_t requestId = 0;
	/// InspectSection bits.
	uint32_t sections = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(requestId, sections);
	}
};

/// injected framework to recorder: the request was armed at this present.
struct InspectArmed
{
	/// Request that was armed.
	uint64_t requestId = 0;
	/// Surface identity every answer refers to.
	uint64_t surface = 0;
	/// Present serial every answer refers to.
	uint64_t serial = 0;
	/// CLOCK_MONOTONIC ns when the present started.
	int64_t armedNs = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(requestId, surface, serial, armedNs);
	}
};

/// Outcome of one answered section.
enum class InspectStatus : uint8_t
{
	/// `body` holds the section JSON (or the surface record carries pixels).
	Ok = 0,
	/// `body` says why the section is not available at this present.
	Unavailable = 1,
};

/// injected framework to recorder: one text section (UI tree or metrics JSON), or any section's unavailability reason.
struct InspectPart
{
	/// Request the part answers.
	uint64_t requestId = 0;
	/// Section answered (exactly one bit).
	InspectSection section = InspectSection::UiTree;
	/// Whether `body` is the section or the reason it is unavailable.
	InspectStatus status = InspectStatus::Ok;
	/// Armed surface.
	uint64_t surface = 0;
	/// Armed present serial.
	uint64_t serial = 0;
	/// UI store generation the section reflects (0 when not applicable).
	uint64_t generation = 0;
	/// JSON text (Ok) or reason (Unavailable).
	LongText body{};

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(requestId, section, status, surface, serial, generation, body);
	}
};

/// Byte layout of captured pixels (one 32-bit texel per pixel, little-endian).
enum class PixelLayout : uint8_t
{
	/// Bytes B, G, R, A.
	Bgra8 = 1,
	/// Bytes R, G, B, A.
	Rgba8 = 2,
	/// 10-bit R in the low bits, 2-bit A in the top bits (A2B10G10R10).
	Rgb10A2 = 3,
	/// 10-bit B in the low bits, 2-bit A in the top bits (A2R10G10B10).
	Bgr10A2 = 4,
};

/// injected framework to recorder: header of one captured surface image; the record carries a memfd of `rowPitch * height` bytes.
struct InspectSurface
{
	/// Request the surface answers.
	uint64_t requestId = 0;
	/// Surface section (exactly one surface bit).
	InspectSection section = InspectSection::SurfaceComposed;
	/// Armed surface.
	uint64_t surface = 0;
	/// Armed present serial.
	uint64_t serial = 0;
	/// Image extent in pixels and bytes per row.
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t rowPitch = 0;
	PixelLayout layout = PixelLayout::Bgra8;
	/// Overlay section: augmenting features rendered into the offscreen target (0: it stayed transparent).
	uint8_t augmented = 0;
	/// Size of the memfd contents.
	uint64_t bytes = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(requestId, section, surface, serial, width, height, rowPitch, layout, augmented, bytes);
	}
};
} // namespace pmon::lin::ipc

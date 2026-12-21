// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/Inspection.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace pmon::lin::insp {
/// Tightly packed 8-bit RGBA image.
struct RgbaImage
{
	/// Extent in pixels.
	uint32_t width = 0;
	uint32_t height = 0;
	/// `width * height * 4` bytes, row-major, top row first.
	std::vector<std::byte> pixels{};
};

/** Converts captured texels of `layout` (`height` rows of `rowPitch` bytes, at least `width * 4` used) to RGBA8.
 * 10-bit channels are scaled to 8 bits and 2-bit alpha to 0/85/170/255. `opaque` forces alpha to 255 (swapchain
 * alpha is usually undefined for opaque presentation). Throws std::invalid_argument when `texels` is too small. */
[[nodiscard]] RgbaImage ConvertToRgba8(std::span<const std::byte> texels, ipc::PixelLayout layout, uint32_t width,
									   uint32_t height, uint32_t rowPitch, bool opaque);

/// Encodes `image` as PNG into `path` (created or truncated with mode 0600); throws std::runtime_error.
void WritePng(const RgbaImage& image, const std::filesystem::path& path);

/// Maps the sealed memfd `fd` of `bytes` bytes read-only and returns a copy of its contents; throws
/// std::runtime_error when the descriptor is not shrink-sealed or smaller than `bytes` (a peer could otherwise
/// truncate it under the mapping).
[[nodiscard]] std::vector<std::byte> ReadSealedMemfd(int fd, uint64_t bytes);
} // namespace pmon::lin::insp

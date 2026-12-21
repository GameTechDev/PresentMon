// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Inspection/SurfaceImage.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

#include <cerrno>
#include <cstring>
#include <format>
#include <stdexcept>
#include <system_error>

namespace pmon::lin::insp {
namespace {
/// 10-bit channel scaled to 8 bits (rounded).
std::byte Scale10_(const uint32_t value) { return (std::byte)(((value & 0x3FFu) * 255u + 511u) / 1023u); }

/// stb write callback appending to a byte vector.
void AppendBytes_(void* context, void* data, const int size)
{
	auto& out = *static_cast<std::vector<unsigned char>*>(context);
	const auto* bytes = static_cast<const unsigned char*>(data);
	out.insert(out.end(), bytes, bytes + size);
}
} // namespace

RgbaImage ConvertToRgba8(const std::span<const std::byte> texels, const ipc::PixelLayout layout, const uint32_t width,
						 const uint32_t height, const uint32_t rowPitch, const bool opaque)
{
	if (rowPitch < (uint64_t)width * 4 || texels.size() < (uint64_t)rowPitch * height) {
		throw std::invalid_argument(
			std::format("{} bytes do not hold {}x{} texels with row pitch {}", texels.size(), width, height, rowPitch));
	}
	RgbaImage image{
		.width = width, .height = height, .pixels = std::vector<std::byte>((std::size_t)width * height * 4)};
	for (uint32_t y = 0; y < height; ++y) {
		const std::byte* row = texels.data() + (std::size_t)y * rowPitch;
		std::byte* outRow = image.pixels.data() + (std::size_t)y * width * 4;
		for (uint32_t x = 0; x < width; ++x) {
			const std::byte* in = row + (std::size_t)x * 4;
			std::byte* out = outRow + (std::size_t)x * 4;
			uint32_t packed = 0;
			std::memcpy(&packed, in, sizeof(packed));
			switch (layout) {
			case ipc::PixelLayout::Bgra8:
				out[0] = in[2];
				out[1] = in[1];
				out[2] = in[0];
				out[3] = in[3];
				break;
			case ipc::PixelLayout::Rgba8:
				std::memcpy(out, in, 4);
				break;
			case ipc::PixelLayout::Rgb10A2:
				out[0] = Scale10_(packed);
				out[1] = Scale10_(packed >> 10);
				out[2] = Scale10_(packed >> 20);
				out[3] = (std::byte)((packed >> 30) * 85u);
				break;
			case ipc::PixelLayout::Bgr10A2:
				out[0] = Scale10_(packed >> 20);
				out[1] = Scale10_(packed >> 10);
				out[2] = Scale10_(packed);
				out[3] = (std::byte)((packed >> 30) * 85u);
				break;
			default:
				throw std::invalid_argument(std::format("unknown pixel layout {}", (int)layout));
			}
			if (opaque) {
				out[3] = (std::byte)0xFF;
			}
		}
	}
	return image;
}

void WritePng(const RgbaImage& image, const std::filesystem::path& path)
{
	std::vector<unsigned char> encoded;
	if (stbi_write_png_to_func(&AppendBytes_, &encoded, (int)image.width, (int)image.height, 4, image.pixels.data(),
							   (int)image.width * 4) == 0) {
		throw std::runtime_error(std::format("PNG encoding of {}x{} image failed", image.width, image.height));
	}
	const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		throw std::system_error(errno, std::generic_category(), "open " + path.string());
	}
	std::size_t written = 0;
	while (written < encoded.size()) {
		const ssize_t n = write(fd, encoded.data() + written, encoded.size() - written);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			const int error = errno;
			(void)close(fd);
			throw std::system_error(error, std::generic_category(), "write " + path.string());
		}
		written += (std::size_t)n;
	}
	if (close(fd) != 0) {
		throw std::system_error(errno, std::generic_category(), "close " + path.string());
	}
}

std::vector<std::byte> ReadSealedMemfd(const int fd, const uint64_t bytes)
{
	const int seals = fcntl(fd, F_GET_SEALS);
	if (seals < 0 || (seals & F_SEAL_SHRINK) == 0) {
		throw std::runtime_error("surface descriptor is not a shrink-sealed memfd");
	}
	struct stat info{};
	if (fstat(fd, &info) != 0 || (uint64_t)info.st_size < bytes) {
		throw std::runtime_error(std::format("surface descriptor holds fewer than {} bytes", bytes));
	}
	if (bytes == 0) {
		return {};
	}
	void* const mapped = mmap(nullptr, (std::size_t)bytes, PROT_READ, MAP_SHARED, fd, 0);
	if (mapped == MAP_FAILED) {
		throw std::system_error(errno, std::generic_category(), "mmap(surface)");
	}
	const auto* begin = static_cast<const std::byte*>(mapped);
	std::vector<std::byte> copy(begin, begin + bytes);
	(void)munmap(mapped, (std::size_t)bytes);
	return copy;
}
} // namespace pmon::lin::insp

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelDrmMemoryQuery.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace pmon::lin::pcom {
namespace {
/// Runs a DRM ioctl with transient retries and throws with stage context on failure.
void RunDrmIoctlOrThrow_(const int fd, const unsigned long request, void* const pArgument,
						 const std::string& driverName, const std::string& renderName, const std::string& stage)
{
	int result = 0;
	do {
		result = ioctl(fd, request, pArgument);
	} while (result == -1 && (errno == EINTR || errno == EAGAIN));
	if (result != 0) {
		const std::error_code error{errno, std::generic_category()};
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::SourceUnavailable,
			std::format("{} DRM {} ioctl failed on /dev/dri/{}: {}", driverName, stage, renderName, error.message())};
	}
}

/// Owns one DRM file descriptor for the duration of a memory query.
class DrmFile
{
public:
	/// Opens the named render node read/write; throws with errno context when opening fails.
	explicit DrmFile(const std::string& renderName)
		: fd_(open(("/dev/dri/" + renderName).c_str(), O_RDWR | O_CLOEXEC))
	{
		if (fd_ < 0) {
			const std::error_code error{errno, std::generic_category()};
			throw IntelDrmMemoryQueryError{
				IntelDrmMemoryQueryFailureKind::SourceUnavailable,
				std::format("failed to open DRM render node /dev/dri/{}: {}", renderName, error.message())};
		}
	}

	/// Closes the successfully opened render node.
	~DrmFile()
	{
		// A close failure cannot invalidate the completed one-shot query; avoid potentially throwing destructor logs.
		(void)close(fd_);
	}

	DrmFile(const DrmFile&) = delete;
	DrmFile& operator=(const DrmFile&) = delete;
	DrmFile(DrmFile&&) = delete;
	DrmFile& operator=(DrmFile&&) = delete;

	/// Returns the owned descriptor.
	[[nodiscard]] int Get() const { return fd_; }
private:
	/// Owned DRM render-node descriptor.
	int fd_ = -1;
};

/// Queries i915 memory regions and sums all device-local instances.
[[nodiscard]] std::uint64_t QueryI915DeviceMemoryBytes_(const int fd, const std::string& renderName)
{
	drm_i915_query_item item{};
	item.query_id = DRM_I915_QUERY_MEMORY_REGIONS;
	drm_i915_query query{};
	query.num_items = 1;
	query.items_ptr = (std::uint64_t)(std::uintptr_t)&item;
	RunDrmIoctlOrThrow_(fd, DRM_IOCTL_I915_QUERY, &query, "i915", renderName, "memory-region size query");
	if (item.length <= 0) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("i915 DRM memory-region size query returned invalid length {} on /dev/dri/{}", item.length,
						renderName)};
	}

	std::vector<std::byte> response((std::size_t)item.length);
	item.data_ptr = (std::uint64_t)(std::uintptr_t)response.data();
	RunDrmIoctlOrThrow_(fd, DRM_IOCTL_I915_QUERY, &query, "i915", renderName, "memory-region data query");
	if (item.length <= 0 || (std::size_t)item.length > response.size()) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("i915 DRM memory-region data query returned invalid length {} for {}-byte buffer on "
						"/dev/dri/{}",
						item.length, response.size(), renderName)};
	}

	constexpr std::size_t regionsOffset = offsetof(drm_i915_query_memory_regions, regions);
	if (response.size() < regionsOffset) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("i915 DRM memory-region response on /dev/dri/{} is too small: {} bytes", renderName,
						response.size())};
	}
	const auto* memoryRegions = reinterpret_cast<const drm_i915_query_memory_regions*>(response.data());
	if ((std::size_t)memoryRegions->num_regions >
		(response.size() - regionsOffset) / sizeof(drm_i915_memory_region_info)) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("i915 DRM memory-region response on /dev/dri/{} reports {} regions outside a {}-byte "
						"buffer",
						renderName, memoryRegions->num_regions, response.size())};
	}
	return SumI915DeviceMemoryBytes(
		std::span<const drm_i915_memory_region_info>(memoryRegions->regions, memoryRegions->num_regions));
}

/// Queries Xe memory regions and sums all VRAM instances.
[[nodiscard]] std::uint64_t QueryXeDeviceMemoryBytes_(const int fd, const std::string& renderName)
{
	drm_xe_device_query query{};
	query.query = DRM_XE_DEVICE_QUERY_MEM_REGIONS;
	RunDrmIoctlOrThrow_(fd, DRM_IOCTL_XE_DEVICE_QUERY, &query, "xe", renderName, "memory-region size query");
	if (query.size == 0) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("Xe DRM memory-region size query returned zero bytes on /dev/dri/{}", renderName)};
	}

	std::vector<std::byte> response(query.size);
	query.data = (std::uint64_t)(std::uintptr_t)response.data();
	RunDrmIoctlOrThrow_(fd, DRM_IOCTL_XE_DEVICE_QUERY, &query, "xe", renderName, "memory-region data query");
	if (query.size > response.size()) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("Xe DRM memory-region data query returned {} bytes for {}-byte buffer on /dev/dri/{}",
						query.size, response.size(), renderName)};
	}

	constexpr std::size_t regionsOffset = offsetof(drm_xe_query_mem_regions, mem_regions);
	if (response.size() < regionsOffset) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("Xe DRM memory-region response on /dev/dri/{} is too small: {} bytes", renderName,
						response.size())};
	}
	const auto* memoryRegions = reinterpret_cast<const drm_xe_query_mem_regions*>(response.data());
	if ((std::size_t)memoryRegions->num_mem_regions > (response.size() - regionsOffset) / sizeof(drm_xe_mem_region)) {
		throw IntelDrmMemoryQueryError{
			IntelDrmMemoryQueryFailureKind::InvalidResponse,
			std::format("Xe DRM memory-region response on /dev/dri/{} reports {} regions outside a {}-byte buffer",
						renderName, memoryRegions->num_mem_regions, response.size())};
	}
	return SumXeDeviceMemoryBytes(
		std::span<const drm_xe_mem_region>(memoryRegions->mem_regions, memoryRegions->num_mem_regions));
}
} // namespace

IntelDrmMemoryQueryError::IntelDrmMemoryQueryError(const IntelDrmMemoryQueryFailureKind kind, std::string message)
	: std::runtime_error(std::move(message))
	, kind_(kind)
{}

std::uint64_t SumI915DeviceMemoryBytes(const std::span<const drm_i915_memory_region_info> regions)
{
	std::uint64_t totalBytes = 0;
	bool foundDeviceMemory = false;
	for (const drm_i915_memory_region_info& region : regions) {
		if (region.region.memory_class != I915_MEMORY_CLASS_DEVICE || region.probed_size == 0) {
			continue;
		}
		if (region.probed_size > std::numeric_limits<std::uint64_t>::max() - totalBytes) {
			throw IntelDrmMemoryQueryError{IntelDrmMemoryQueryFailureKind::Overflow,
										   "i915 DRM device-memory region sizes overflow uint64"};
		}
		totalBytes += region.probed_size;
		foundDeviceMemory = true;
	}
	if (!foundDeviceMemory) {
		throw IntelDrmMemoryQueryError{IntelDrmMemoryQueryFailureKind::NoDeviceMemory,
									   "i915 DRM query reported no non-empty device-memory regions"};
	}
	return totalBytes;
}

std::uint64_t SumXeDeviceMemoryBytes(const std::span<const drm_xe_mem_region> regions)
{
	std::uint64_t totalBytes = 0;
	bool foundDeviceMemory = false;
	for (const drm_xe_mem_region& region : regions) {
		if (region.mem_class != DRM_XE_MEM_REGION_CLASS_VRAM || region.total_size == 0) {
			continue;
		}
		if (region.total_size > std::numeric_limits<std::uint64_t>::max() - totalBytes) {
			throw IntelDrmMemoryQueryError{IntelDrmMemoryQueryFailureKind::Overflow,
										   "Xe DRM VRAM region sizes overflow uint64"};
		}
		totalBytes += region.total_size;
		foundDeviceMemory = true;
	}
	if (!foundDeviceMemory) {
		throw IntelDrmMemoryQueryError{IntelDrmMemoryQueryFailureKind::NoDeviceMemory,
									   "Xe DRM query reported no non-empty VRAM regions"};
	}
	return totalBytes;
}

std::uint64_t QueryIntelDrmDeviceMemoryBytes(const std::string& renderName, const std::string& driverName)
{
	const DrmFile drmFile(renderName);
	if (driverName == "i915") {
		return QueryI915DeviceMemoryBytes_(drmFile.Get(), renderName);
	}
	if (driverName == "xe") {
		return QueryXeDeviceMemoryBytes_(drmFile.Get(), renderName);
	}
	throw IntelDrmMemoryQueryError{
		IntelDrmMemoryQueryFailureKind::UnsupportedDriver,
		std::format("unsupported Intel DRM driver '{}' for /dev/dri/{}", driverName, renderName)};
}
} // namespace pmon::lin::pcom

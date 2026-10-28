// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelGpuVramTotalQuery.h"
#include "Parse.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

#include <drm/i915_drm.h>
#include <drm/xe_drm.h>

namespace pmon::lin::pcom {
namespace {
[[nodiscard]] int DrmIoctl_(const int fd, const unsigned long request, void* arg)
{
	int ret = 0;
	do {
		ret = ioctl(fd, request, arg);
	} while (ret == -1 && (errno == EINTR || errno == EAGAIN));
	return ret;
}

[[nodiscard]] std::optional<uint64_t> QueryI915VramTotal_(const int fd)
{
	int32_t length = 0;
	drm_i915_query_item item{};
	item.query_id = DRM_I915_QUERY_MEMORY_REGIONS;
	item.length = 0;
	item.flags = 0;
	item.data_ptr = 0;

	drm_i915_query args{};
	args.num_items = 1;
	args.flags = 0;
	args.items_ptr = reinterpret_cast<uintptr_t>(&item);

	if (DrmIoctl_(fd, DRM_IOCTL_I915_QUERY, &args) != 0 || item.length < 0) {
		return std::nullopt;
	}

	length = item.length;
	std::vector<std::byte> buffer(static_cast<std::size_t>(length));
	item.data_ptr = reinterpret_cast<uintptr_t>(buffer.data());
	item.length = length;

	if (DrmIoctl_(fd, DRM_IOCTL_I915_QUERY, &args) != 0 || item.length < 0) {
		return std::nullopt;
	}

	const auto* regions = reinterpret_cast<const drm_i915_query_memory_regions*>(buffer.data());
	for (uint32_t i = 0; i < regions->num_regions; ++i) {
		const drm_i915_memory_region_info region = regions->regions[i];
		if (region.region.memory_class != I915_MEMORY_CLASS_DEVICE) {
			continue;
		}
		return region.probed_size;
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<uint64_t> QueryXeVramTotal_(const int fd)
{
	drm_xe_device_query query{};
	query.query = DRM_XE_DEVICE_QUERY_MEM_REGIONS;
	query.size = 0;
	query.data = 0;

	if (DrmIoctl_(fd, DRM_IOCTL_XE_DEVICE_QUERY, &query) != 0 || query.size == 0) {
		return std::nullopt;
	}

	std::vector<std::byte> buffer(query.size);
	query.data = reinterpret_cast<uintptr_t>(buffer.data());

	if (DrmIoctl_(fd, DRM_IOCTL_XE_DEVICE_QUERY, &query) != 0) {
		return std::nullopt;
	}

	const auto* regions = reinterpret_cast<const drm_xe_query_mem_regions*>(buffer.data());
	for (uint32_t i = 0; i < regions->num_mem_regions; ++i) {
		const drm_xe_mem_region region = regions->mem_regions[i];
		if (region.mem_class != DRM_XE_MEM_REGION_CLASS_VRAM) {
			continue;
		}
		return region.total_size;
	}
	return std::nullopt;
}
} // namespace

std::optional<uint64_t> ReadIntelGpuVramTotalSysfs(const std::string& sysfsPath)
{
	if (sysfsPath.empty()) {
		return std::nullopt;
	}
	std::ifstream file(sysfsPath);
	if (!file) {
		return std::nullopt;
	}
	std::string line;
	if (!std::getline(file, line)) {
		return std::nullopt;
	}
	return ParseUint64Field(line);
}

std::optional<uint64_t> QueryIntelGpuVramTotalDrm(const std::string& pciBdf, const std::string& driverName)
{
	if (pciBdf.empty()) {
		return std::nullopt;
	}
	const std::string cardPath = "/dev/dri/by-path/pci-" + pciBdf + "-card";
	const int fd = open(cardPath.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return std::nullopt;
	}
	std::optional<uint64_t> total;
	if (driverName == "i915") {
		total = QueryI915VramTotal_(fd);
	} else if (driverName == "xe") {
		total = QueryXeVramTotal_(fd);
	}
	close(fd);
	return total;
}

std::optional<uint64_t> ResolveIntelGpuVramTotalBytes(const std::string& pciBdf, const std::string& driverName,
													  const std::string& sysfsPath)
{
	if (const auto fromSysfs = ReadIntelGpuVramTotalSysfs(sysfsPath)) {
		return fromSysfs;
	}
	return QueryIntelGpuVramTotalDrm(pciBdf, driverName);
}

std::optional<double> IntelGpuPowerLimitWattsFromMicroWatts(const std::optional<uint64_t> capMicroWatts,
															const std::optional<uint64_t> maxMicroWatts)
{
	if (capMicroWatts) {
		return static_cast<double>(*capMicroWatts) / 1'000'000.0;
	}
	if (maxMicroWatts) {
		return static_cast<double>(*maxMicroWatts) / 1'000'000.0;
	}
	return std::nullopt;
}
} // namespace pmon::lin::pcom

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DeviceFingerprint.h"
#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "MeasurementInternalIds.h"
#include <Measurement/StreamCatalog.h>
#include "StreamPollPresets.h"
#include "ProviderFactoryRegistry.h"
#include "StreamFormatPresets.h"

#include <cstddef>
#include <cstdint>
#include <dirent.h>
#include <memory>
#include <optional>
#include <string_view>
#include <sys/types.h>
#include <unistd.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace pmon::lin::msr::metadata {
namespace {
[[nodiscard]] std::string PciBdfFromRenderNode_(const std::string& renderName)
{
	const std::string deviceLink = "/sys/class/drm/" + renderName + "/device";
	std::array<char, 512> buffer{};
	const ssize_t len = readlink(deviceLink.c_str(), buffer.data(), buffer.size() - 1);
	if (len <= 0) {
		return {};
	}
	buffer[static_cast<std::size_t>(len)] = '\0';
	const std::string target(buffer.data());
	const auto slash = target.find_last_of('/');
	if (slash == std::string::npos) {
		return target;
	}
	return target.substr(slash + 1);
}

[[nodiscard]] bool PciDeviceSysfsReadable_(const std::string& bdf)
{
	return access(("/sys/bus/pci/devices/" + bdf).c_str(), F_OK) == 0;
}

[[nodiscard]] std::set<std::string> DiscoverPciBdfs_()
{
	std::set<std::string> bdfs;
	DIR* drmDir = opendir("/sys/class/drm");
	if (drmDir == nullptr) {
		return bdfs;
	}
	while (const dirent* entry = readdir(drmDir)) {
		const std::string name(entry->d_name);
		if (!name.starts_with("renderD")) {
			continue;
		}
		const std::string bdf = PciBdfFromRenderNode_(name);
		if (!bdf.empty()) {
			bdfs.insert(bdf);
		}
	}
	closedir(drmDir);
	return bdfs;
}

/// Static GPU identity strings from resolved device fingerprints.
class DeviceMetadataStreamProvider final : public IStreamProvider
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "pmon_device_metadata"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override
	{
		deviceNamesById_.clear();
		std::vector<ProviderDeviceCatalog> catalogs;
		ProviderDeviceId nextDeviceId{1};
		for (const auto& bdf : DiscoverPciBdfs_()) {
			const ProviderDeviceId deviceId = nextDeviceId;
			nextDeviceId = ProviderDeviceId{nextDeviceId.value + 1};
			const std::string displayName = ReadPciDeviceDisplayName(bdf);
			deviceNamesById_[deviceId] = displayName.empty() ? bdf : displayName;
			ProviderDeviceCatalog gpu{};
			gpu.deviceId = deviceId;
			gpu.fingerprint = DeviceFingerprint::GraphicsAdapter(bdf, displayName);
			gpu.streams = {
				{.catalogId = "#gpu_device_name",
				 .csvColumnName = "GPUDeviceName",
				 .exportOrdinal = 600,
				 .priority = 5,
				 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
				 .delivery = StreamDelivery::Static,
				 .inputCatalogIds = {},
				 .available = PciDeviceSysfsReadable_(bdf),
				 .valueFormat = ::pmon::lin::pcom::fmt::kString,
				 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
			};
			catalogs.push_back(std::move(gpu));
		}
		return catalogs;
	}

	void ActivateStreamBinding(const ResolvedStreamBinding&, IEventSink&, WorkloadPid, std::optional<uint64_t>) override
	{}

	void DeactivateAllBindings() override {}

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																 WorkloadPid) override
	{
		if (!binding.providerDeviceId || binding.catalogId != "#gpu_device_name") {
			return std::nullopt;
		}
		const auto it = deviceNamesById_.find(*binding.providerDeviceId);
		if (it == deviceNamesById_.end()) {
			return std::nullopt;
		}
		return it->second;
	}
private:
	std::map<ProviderDeviceId, std::string> deviceNamesById_;
};
} // namespace

namespace {
const bool kRegisterDeviceMetadataProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler&) { return std::make_unique<DeviceMetadataStreamProvider>(); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::metadata

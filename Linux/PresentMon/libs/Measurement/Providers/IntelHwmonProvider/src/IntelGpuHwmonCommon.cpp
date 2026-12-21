// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelGpuHwmonCommon.h"

#include "Parse.h"
#include "PollSourceReadState.h"
#include "ReusableTextFile.h"
#include "StreamFormatPresets.h"

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamValueFormat.h>
#include <array>
#include <cstddef>
#include <dirent.h>
#include <fstream>
#include <sys/types.h>
#include <unistd.h>

namespace pmon::lin::msr::intel_hwmon {
namespace pcom = pmon::lin::pcom;
namespace {
using pmon::lin::pcom::ParseUint64Field;
using pmon::lin::pcom::ReusableTextFile;

[[nodiscard]] std::optional<std::string> ReadSingleLine_(const std::string& path)
{
	std::ifstream file(path);
	if (!file) {
		return std::nullopt;
	}
	std::string value;
	std::getline(file, value);
	return value;
}

[[nodiscard]] std::optional<uint64_t> ReadUint64File_(const std::string& path)
{
	const auto line = ReadSingleLine_(path);
	if (!line) {
		return std::nullopt;
	}
	return ParseUint64Field(*line);
}

[[nodiscard]] bool PathReadable_(const std::string& path) { return access(path.c_str(), R_OK) == 0; }

[[nodiscard]] bool GpuPowerProbeOk_(const IntelGpuHwmonBindingPaths& paths)
{
	return PathReadable_(paths.powerPath) || PathReadable_(paths.energyPath);
}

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

[[nodiscard]] std::string CardNameFromPciBdf_(const std::string& bdf)
{
	const std::string drmRoot = "/sys/bus/pci/devices/" + bdf + "/drm";
	DIR* drmDir = opendir(drmRoot.c_str());
	if (drmDir == nullptr) {
		return {};
	}
	while (const dirent* entry = readdir(drmDir)) {
		const std::string name(entry->d_name);
		if (name.starts_with("card") && name.find('-') == std::string::npos) {
			closedir(drmDir);
			return name;
		}
	}
	closedir(drmDir);
	return {};
}

[[nodiscard]] std::vector<std::string> GpuCoreClockProbePaths_(const std::string& bdf, const std::string& hwmonPath)
{
	std::vector<std::string> paths;
	if (!hwmonPath.empty()) {
		paths.push_back(hwmonPath + "/freq1_input");
	}
	const std::string card = CardNameFromPciBdf_(bdf);
	if (card.empty()) {
		return paths;
	}
	const std::string cardRoot = "/sys/bus/pci/devices/" + bdf + "/drm/" + card;
	paths.push_back(cardRoot + "/gt/gt0/rps_act_freq_mhz");
	paths.push_back(cardRoot + "/gt/gt0/rps_cur_freq_mhz");
	paths.push_back(cardRoot + "/gt_act_freq_mhz");
	paths.push_back(cardRoot + "/gt_cur_freq_mhz");
	return paths;
}

[[nodiscard]] std::optional<double> ReadGpuFrequencyMhz_(const std::vector<std::string>& paths)
{
	for (const auto& path : paths) {
		const auto raw = ReadUint64File_(path);
		if (!raw || *raw == 0) {
			continue;
		}
		if (*raw > 1'000'000) {
			return static_cast<double>(*raw) / 1'000'000.0;
		}
		return static_cast<double>(*raw);
	}
	return std::nullopt;
}

void ApplyI915Paths_(const std::string& hwmonPath, const std::string& bdf, IntelGpuHwmonBindingPaths& paths)
{
	paths.powerPath = hwmonPath + "/power1_input";
	paths.energyPath = hwmonPath + "/energy1_input";
	paths.tempPath = hwmonPath + "/temp1_input";
	paths.coreClockPaths = GpuCoreClockProbePaths_(bdf, hwmonPath);
	paths.memClockPath = hwmonPath + "/freq2_input";
	paths.coreClockMaxPath = hwmonPath + "/freq1_max";
	paths.memClockMaxPath = hwmonPath + "/freq2_max";
	paths.powerCapPath = hwmonPath + "/power1_cap";
	paths.powerLimitMaxPath = hwmonPath + "/power1_max";
	paths.vramTotalPath = "/sys/bus/pci/devices/" + bdf + "/mem_info_vram_total";
}

void ApplyXePaths_(const std::string& hwmonPath, const std::string& bdf, IntelGpuHwmonBindingPaths& paths)
{
	paths.powerPath = hwmonPath + "/power2_input";
	paths.energyPath = hwmonPath + "/energy2_input";
	paths.tempPath = hwmonPath + "/temp2_input";
	paths.coreClockPaths.clear();
	paths.memClockPath = hwmonPath + "/freq2_input";
	paths.coreClockMaxPath.clear();
	paths.memClockMaxPath = hwmonPath + "/freq2_max";
	paths.powerCapPath = hwmonPath + "/power2_cap";
	paths.powerLimitMaxPath = hwmonPath + "/power2_max";
	paths.vramTotalPath = "/sys/bus/pci/devices/" + bdf + "/mem_info_vram_total";
}

[[nodiscard]] bool VramTotalProbeOk_(const IntelGpuHwmonBindingPaths& paths)
{
	return PathReadable_(paths.vramTotalPath);
}

[[nodiscard]] bool PowerLimitProbeOk_(const IntelGpuHwmonBindingPaths& paths)
{
	return PathReadable_(paths.powerCapPath) || PathReadable_(paths.powerLimitMaxPath);
}
} // namespace

std::optional<double> SelectIntelGpuPowerLimitWatts(const std::optional<uint64_t> capMicroWatts,
													const std::optional<uint64_t> maxMicroWatts)
{
	if (capMicroWatts) {
		return (double)*capMicroWatts / 1'000'000.0;
	}
	if (maxMicroWatts) {
		return (double)*maxMicroWatts / 1'000'000.0;
	}
	return std::nullopt;
}

std::map<std::string, IntelGpuHwmonBindingPaths> DiscoverIntelGpuHwmonBindingsForDriver(const std::string& driverName)
{
	std::map<std::string, IntelGpuHwmonBindingPaths> byPciBdf;
	DIR* drmDir = opendir("/sys/class/drm");
	if (drmDir == nullptr) {
		return byPciBdf;
	}
	while (const dirent* entry = readdir(drmDir)) {
		const std::string name(entry->d_name);
		if (!name.starts_with("renderD")) {
			continue;
		}
		const std::string bdf = PciBdfFromRenderNode_(name);
		if (bdf.empty()) {
			continue;
		}
		const std::string hwmonRoot = "/sys/class/drm/" + name + "/device/hwmon";
		DIR* hwmonDir = opendir(hwmonRoot.c_str());
		if (hwmonDir == nullptr) {
			continue;
		}
		while (const dirent* hwEntry = readdir(hwmonDir)) {
			if (hwEntry->d_name[0] == '.') {
				continue;
			}
			const std::string hwmonPath = hwmonRoot + '/' + hwEntry->d_name;
			const auto hwmonDriver = ReadSingleLine_(hwmonPath + "/name");
			if (!hwmonDriver || *hwmonDriver != driverName) {
				continue;
			}
			IntelGpuHwmonBindingPaths paths{};
			paths.pciBdf = bdf;
			if (driverName == "i915") {
				ApplyI915Paths_(hwmonPath, bdf, paths);
			} else {
				ApplyXePaths_(hwmonPath, bdf, paths);
			}
			byPciBdf[paths.pciBdf] = std::move(paths);
			break;
		}
		closedir(hwmonDir);
	}
	closedir(drmDir);
	return byPciBdf;
}

IntelGpuHwmonStreamProviderBase::IntelGpuHwmonStreamProviderBase(PollScheduler& pollScheduler, std::string driverName,
																 std::string_view providerNamespace,
																 const bool exposeCoreClockStreams)
	: StreamProviderBase(pollScheduler)
	, driverName_(std::move(driverName))
	, providerNamespace_(providerNamespace)
	, exposeCoreClockStreams_(exposeCoreClockStreams)
{}

std::vector<ProviderDeviceCatalog> IntelGpuHwmonStreamProviderBase::DiscoverStreamsByDevice(WorkloadPid)
{
	const auto byPciBdf = DiscoverIntelGpuHwmonBindingsForDriver(driverName_);
	bindingsCache_.clear();
	std::vector<ProviderDeviceCatalog> devices;
	ProviderDeviceId nextDeviceId{1};
	for (const auto& [pciBdf, paths] : byPciBdf) {
		(void)pciBdf;
		const bool powerOk = GpuPowerProbeOk_(paths);
		const bool tempOk = PathReadable_(paths.tempPath);
		const bool coreClockOk = exposeCoreClockStreams_ && ReadGpuFrequencyMhz_(paths.coreClockPaths).has_value();
		const bool coreClockMaxOk = exposeCoreClockStreams_ && !paths.coreClockMaxPath.empty() &&
									ReadGpuFrequencyMhz_({paths.coreClockMaxPath}).has_value();
		const bool memClockOk = ReadUint64File_(paths.memClockPath).has_value();
		const bool memClockMaxOk = ReadUint64File_(paths.memClockMaxPath).has_value();
		const bool vramTotalOk = VramTotalProbeOk_(paths);
		const bool powerCapOk = PowerLimitProbeOk_(paths);

		ProviderDeviceCatalog device{};
		const ProviderDeviceId deviceId = nextDeviceId;
		nextDeviceId = ProviderDeviceId{nextDeviceId.value + 1};
		device.deviceId = deviceId;
		device.fingerprint = DeviceFingerprint::GraphicsAdapter(paths.pciBdf);
		bindingsCache_[deviceId] = std::move(paths);
		device.streams = {
			{.catalogId = "#gpu_power_w",
			 .csvColumnName = "GPUPower",
			 .exportOrdinal = 1300,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = powerOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kPowerWatt,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledPower},
			{.catalogId = "#gpu_temp_celsius",
			 .csvColumnName = "GPUTemperature",
			 .exportOrdinal = 1500,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = tempOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kTempCelsius,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTemperature,
			 .aggregationBinding = aggb::kSegmentHold},
			{.catalogId = "#gpu_core_clock_mhz",
			 .csvColumnName = "GPUFrequency",
			 .exportOrdinal = 1600,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = coreClockOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFrequencyMegaHertz,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
			{.catalogId = "#gpu_core_clock_max_mhz",
			 .csvColumnName = "GPUFrequencyMax",
			 .visibility = StreamVisibility::Private,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = coreClockMaxOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFrequencyMegaHertz,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
			{.catalogId = "#gpu_mem_clock_mhz",
			 .csvColumnName = "VRAMFrequency",
			 .exportOrdinal = 1700,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = memClockOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFrequencyMegaHertz,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
			{.catalogId = "#gpu_mem_clock_max_mhz",
			 .csvColumnName = "GPUMemoryFrequencyMax",
			 .visibility = StreamVisibility::Private,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = memClockMaxOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFrequencyMegaHertz,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
			{.catalogId = "#gpu_vram_total_bytes",
			 .csvColumnName = "GPUMemTotalSize",
			 .exportOrdinal = 1450,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = vramTotalOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportInteger,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
			{.catalogId = "#gpu_power_limit_w",
			 .csvColumnName = "GPUPowerLimit",
			 .visibility = StreamVisibility::Private,
			 .priority = 15,
			 .streamBinding = StreamBindingRequirement::LogicalDeviceId,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = powerCapOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kPowerWatt,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
		};
		devices.push_back(std::move(device));
	}
	return devices;
}

void IntelGpuHwmonStreamProviderBase::ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink,
															WorkloadPid workloadPid,
															std::optional<uint64_t> pollPeriodNs)
{
	if (binding.providerDeviceId) {
		const auto it = bindingsCache_.find(*binding.providerDeviceId);
		if (it != bindingsCache_.end()) {
			OpenPollPaths_(it->second, binding.catalogId);
		}
	}
	StreamProviderBase::ActivateStreamBinding(binding, sink, workloadPid, pollPeriodNs);
}

void IntelGpuHwmonStreamProviderBase::DeactivateAllBindings()
{
	for (auto& [path, file] : sysfsFiles_) {
		(void)path;
		file.Close();
	}
	sysfsFiles_.clear();
	sysfsReadState_.clear();
	energyState_.clear();
	StreamProviderBase::DeactivateAllBindings();
}

std::optional<StreamPayload> IntelGpuHwmonStreamProviderBase::QueryStaticStream(const ResolvedStreamBinding& binding,
																				WorkloadPid)
{
	if (!binding.providerDeviceId) {
		return std::nullopt;
	}
	const auto it = bindingsCache_.find(*binding.providerDeviceId);
	if (it == bindingsCache_.end()) {
		return std::nullopt;
	}
	OpenStaticPaths_(it->second, binding.catalogId);
	return QueryStaticFromPaths_(binding, it->second);
}

void IntelGpuHwmonStreamProviderBase::EnsureFileOpen_(const std::string& path)
{
	if (path.empty()) {
		return;
	}
	auto& file = sysfsFiles_[path];
	if (!file.IsOpen()) {
		(void)file.Open(path);
	}
}

void IntelGpuHwmonStreamProviderBase::NoteSysfsIoFailure_(const std::string& path, const std::string_view detail)
{
	pcom::NotePollSourceReadFailure(sysfsReadState_[path],
									std::string(providerNamespace_) + ": " + std::string(detail) + " '" + path + "'");
}

void IntelGpuHwmonStreamProviderBase::NoteSysfsIoSuccess_(const std::string& path)
{
	pcom::NotePollSourceReadSuccess(sysfsReadState_[path]);
}

std::optional<uint64_t> IntelGpuHwmonStreamProviderBase::ReadUint64Path_(const std::string& path)
{
	if (path.empty()) {
		return std::nullopt;
	}
	EnsureFileOpen_(path);
	auto& file = sysfsFiles_[path];
	if (!file.IsOpen()) {
		NoteSysfsIoFailure_(path, "failed to open");
		return std::nullopt;
	}
	const auto line = file.ReadFirstLine();
	if (!line) {
		NoteSysfsIoFailure_(path, "failed to read");
		return std::nullopt;
	}
	NoteSysfsIoSuccess_(path);
	return ParseUint64Field(*line);
}

std::optional<double> IntelGpuHwmonStreamProviderBase::ReadGpuFrequencyMhzFromPaths_(
	const std::vector<std::string>& paths)
{
	for (const auto& path : paths) {
		const auto raw = ReadUint64Path_(path);
		if (!raw || *raw == 0) {
			continue;
		}
		if (*raw > 1'000'000) {
			return static_cast<double>(*raw) / 1'000'000.0;
		}
		return static_cast<double>(*raw);
	}
	return std::nullopt;
}

void IntelGpuHwmonStreamProviderBase::OpenPollPaths_(const IntelGpuHwmonBindingPaths& paths,
													 const std::string_view catalogId)
{
	if (catalogId == "#gpu_power_w") {
		EnsureFileOpen_(paths.powerPath);
		EnsureFileOpen_(paths.energyPath);
	} else if (catalogId == "#gpu_temp_celsius") {
		EnsureFileOpen_(paths.tempPath);
	} else if (catalogId == "#gpu_core_clock_mhz") {
		for (const auto& path : paths.coreClockPaths) {
			EnsureFileOpen_(path);
		}
	} else if (catalogId == "#gpu_mem_clock_mhz") {
		EnsureFileOpen_(paths.memClockPath);
	}
}

void IntelGpuHwmonStreamProviderBase::OpenStaticPaths_(const IntelGpuHwmonBindingPaths& paths,
													   const std::string_view catalogId)
{
	if (catalogId == "#gpu_core_clock_max_mhz") {
		EnsureFileOpen_(paths.coreClockMaxPath);
	} else if (catalogId == "#gpu_mem_clock_max_mhz") {
		EnsureFileOpen_(paths.memClockMaxPath);
	} else if (catalogId == "#gpu_power_limit_w") {
		EnsureFileOpen_(paths.powerCapPath);
		EnsureFileOpen_(paths.powerLimitMaxPath);
	} else if (catalogId == "#gpu_vram_total_bytes") {
		EnsureFileOpen_(paths.vramTotalPath);
	}
}

std::optional<StreamPayload> IntelGpuHwmonStreamProviderBase::QueryStaticFromPaths_(
	const ResolvedStreamBinding& binding, const IntelGpuHwmonBindingPaths& paths)
{
	if (binding.catalogId == "#gpu_core_clock_max_mhz") {
		if (const auto mhz = ReadGpuFrequencyMhzFromPaths_({paths.coreClockMaxPath})) {
			return *mhz;
		}
		return std::nullopt;
	}
	if (binding.catalogId == "#gpu_mem_clock_max_mhz") {
		if (const auto raw = ReadUint64Path_(paths.memClockMaxPath)) {
			if (*raw > 0) {
				const double mhz =
					*raw > 1'000'000 ? static_cast<double>(*raw) / 1'000'000.0 : static_cast<double>(*raw);
				return mhz;
			}
		}
		return std::nullopt;
	}
	if (binding.catalogId == "#gpu_power_limit_w") {
		const std::optional<uint64_t> capUw =
			paths.powerCapPath.empty() ? std::nullopt : ReadUint64Path_(paths.powerCapPath);
		const std::optional<uint64_t> maxUw =
			paths.powerLimitMaxPath.empty() ? std::nullopt : ReadUint64Path_(paths.powerLimitMaxPath);
		if (const auto watts = SelectIntelGpuPowerLimitWatts(capUw, maxUw)) {
			return *watts;
		}
		return std::nullopt;
	}
	if (binding.catalogId == "#gpu_vram_total_bytes") {
		if (!paths.vramTotalPath.empty()) {
			if (const auto bytes = ReadUint64Path_(paths.vramTotalPath)) {
				return pmon::lin::msr::EncodeByteCountForFormat(static_cast<double>(*bytes),
																::pmon::lin::pcom::fmt::kBytesExportInteger);
			}
		}
		return std::nullopt;
	}
	return std::nullopt;
}

PollBootstrapKind IntelGpuHwmonStreamProviderBase::PollBootstrapKindForBinding_(
	const ResolvedStreamBinding& binding) const
{
	if (binding.catalogId == "#gpu_power_w") {
		return PollBootstrapKind::DeltaFastPollSequence;
	}
	if (binding.catalogId == "#gpu_temp_celsius" || binding.catalogId == "#gpu_core_clock_mhz" ||
		binding.catalogId == "#gpu_mem_clock_mhz") {
		return PollBootstrapKind::ImmediateSample;
	}
	return PollBootstrapKind::None;
}

void IntelGpuHwmonStreamProviderBase::OnPollStream_(StreamId streamId, uint64_t nowNs)
{
	const auto* polled = FindBinding(streamId);
	if (polled == nullptr || !polled->providerDeviceId) {
		return;
	}
	const auto pathIt = bindingsCache_.find(*polled->providerDeviceId);
	if (pathIt == bindingsCache_.end()) {
		return;
	}
	const IntelGpuHwmonBindingPaths& paths = pathIt->second;
	if (polled->catalogId == "#gpu_power_w") {
		PollGpuPower_(paths.pciBdf, paths, *polled, nowNs);
	} else if (polled->catalogId == "#gpu_temp_celsius") {
		if (const auto tempMilliC = ReadUint64Path_(paths.tempPath)) {
			EmitMeasurement(polled->streamId, TimestampNs{nowNs}, static_cast<double>(*tempMilliC) / 1000.0);
		}
	} else if (polled->catalogId == "#gpu_core_clock_mhz" && exposeCoreClockStreams_) {
		if (const auto mhz = ReadGpuFrequencyMhzFromPaths_(paths.coreClockPaths)) {
			EmitMeasurement(polled->streamId, TimestampNs{nowNs}, *mhz);
		}
	} else if (polled->catalogId == "#gpu_mem_clock_mhz") {
		if (const auto raw = ReadUint64Path_(paths.memClockPath)) {
			if (*raw > 0) {
				const double mhz =
					*raw > 1'000'000 ? static_cast<double>(*raw) / 1'000'000.0 : static_cast<double>(*raw);
				EmitMeasurement(polled->streamId, TimestampNs{nowNs}, mhz);
			}
		}
	}
}

void IntelGpuHwmonStreamProviderBase::PollGpuPower_(const std::string& pciBdf, const IntelGpuHwmonBindingPaths& paths,
													const ResolvedStreamBinding& powerBinding, uint64_t nowNs)
{
	if (const auto powerUw = ReadUint64Path_(paths.powerPath)) {
		EmitMeasurement(powerBinding.streamId, TimestampNs{nowNs}, static_cast<double>(*powerUw) / 1'000'000.0);
	} else if (const auto energyUj = ReadUint64Path_(paths.energyPath)) {
		auto& state = energyState_[pciBdf];
		if (!state.hasBaseline) {
			state.value = static_cast<double>(*energyUj);
			state.tNs = nowNs;
			state.hasBaseline = true;
		} else {
			const double deltaUj = static_cast<double>(*energyUj) - state.value;
			const uint64_t deltaNs = nowNs > state.tNs ? nowNs - state.tNs : 0;
			state.value = static_cast<double>(*energyUj);
			state.tNs = nowNs;
			if (deltaNs > 0 && deltaUj >= 0.0) {
				const double watts = deltaUj / (static_cast<double>(deltaNs) / 1e9) / 1'000'000.0;
				EmitMeasurement(powerBinding.streamId, TimestampNs{nowNs}, watts);
			}
		}
	}
}
} // namespace pmon::lin::msr::intel_hwmon

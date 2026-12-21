// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IStreamProvider.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "MeasurementInternalIds.h"
#include "PollScheduler.h"
#include <Measurement/StreamCatalog.h>
#include "StreamFormatPresets.h"
#include "StreamProviderBase.h"
#include "Parse.h"
#include "PollSourceReadState.h"
#include "ReusableTextFile.h"
#include "ProviderFactoryRegistry.h"

#include <CommonUtilities/ReadFileToString.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace pmon::lin::msr::proc {
namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;
namespace {
using pmon::lin::pcom::NotePollSourceReadFailure;
using pmon::lin::pcom::NotePollSourceReadSuccess;
using pmon::lin::pcom::ParseCpuinfoAvgMhz;
using pmon::lin::pcom::ParseMeminfoKbValue;
using pmon::lin::pcom::ParseProcStatAggregateCpu;
using pmon::lin::pcom::ParseProcStatusVmRssKb;
using pmon::lin::pcom::PollIoAbsenceExpectation;
using pmon::lin::pcom::PollSourceReadState;
using pmon::lin::pcom::ReusableTextFile;
using pmon::lin::util::ReadFileToString;

[[nodiscard]] bool PathReadable_(const std::string& path) { return access(path.c_str(), R_OK) == 0; }

constexpr const char* kProcStatPath = "/proc/stat";
constexpr const char* kProcMeminfoPath = "/proc/meminfo";
constexpr const char* kProcCpuinfoPath = "/proc/cpuinfo";

/// /proc and meminfo metrics (device-less system + workload-scoped RSS).
class ProcStreamProvider final : public StreamProviderBase
{
public:
	explicit ProcStreamProvider(PollScheduler& pollScheduler)
		: StreamProviderBase(pollScheduler)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "pmon_proc"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid workloadPid) override
	{
		const bool statOk = PathReadable_(kProcStatPath);
		const bool meminfoOk = PathReadable_(kProcMeminfoPath);
		const bool cpuinfoOk = PathReadable_(kProcCpuinfoPath);
		const auto memContent = meminfoOk ? ReadFileToString(kProcMeminfoPath) : std::string{};
		const bool memTotalOk = meminfoOk && ParseMeminfoKbValue(memContent, "MemTotal").has_value();
		const bool swapTotalOk = meminfoOk && ParseMeminfoKbValue(memContent, "SwapTotal").has_value();
		const bool memUsedOk = meminfoOk && ParseMeminfoKbValue(memContent, "MemTotal").has_value() &&
							   ParseMeminfoKbValue(memContent, "MemAvailable").has_value();
		const bool swapUsedOk = meminfoOk && ParseMeminfoKbValue(memContent, "SwapTotal").has_value() &&
								ParseMeminfoKbValue(memContent, "SwapFree").has_value();
		const bool cpuMhzOk = cpuinfoOk && ParseCpuinfoAvgMhz(ReadFileToString(kProcCpuinfoPath)).has_value();

		ProviderDeviceCatalog system{};
		system.fingerprint = std::nullopt;
		system.streams = {
			{.catalogId = "#cpu_util_percent",
			 .csvColumnName = "CPUUtilization",
			 .exportOrdinal = 1800,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = statOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kPercentFloat,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry,
			 .aggregationBinding = aggb::kSegmentHold},
			{.catalogId = "#system_ram_used_bytes",
			 .csvColumnName = "SystemMemoryUsed",
			 .exportOrdinal = 2300,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = memUsedOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportGibi,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
			{.catalogId = "#swap_used_bytes",
			 .csvColumnName = "SwapMemoryUsed",
			 .exportOrdinal = 2400,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = swapUsedOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportGibi,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
			{.catalogId = "#cpu_frequency_ghz",
			 .csvColumnName = "CPUFrequency",
			 .exportOrdinal = 1900,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = cpuMhzOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kFrequencyGigaHertz,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
			{.catalogId = "#system_ram_total_bytes",
			 .csvColumnName = "SystemMemoryTotal",
			 .visibility = StreamVisibility::Private,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = memTotalOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportGibi,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
			{.catalogId = "#swap_total_bytes",
			 .csvColumnName = "SwapMemoryTotal",
			 .visibility = StreamVisibility::Private,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::None,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = swapTotalOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportGibi,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
		};

		const int probePid = workloadPid && workloadPid.value > 0 ? workloadPid.value : static_cast<int>(getpid());
		const std::string probeStatusPath = "/proc/" + std::to_string(probePid) + "/status";
		const bool rssProbeOk = PathReadable_(probeStatusPath);
		const bool workloadProcOk = PathReadable_("/proc");

		ProviderDeviceCatalog workload{};
		workload.fingerprint = std::nullopt;
		workload.streams = {
			{.catalogId = "#process_rss_bytes",
			 .csvColumnName = "ProcessMemoryUsed",
			 .exportOrdinal = 2200,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::WorkloadPid,
			 .delivery = StreamDelivery::Event,
			 .inputCatalogIds = {},
			 .available = rssProbeOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kBytesExportGibi,
			 .pollSchedule = ::pmon::lin::pcom::poll::kPolledTelemetry},
			{.catalogId = "#workload_name",
			 .csvColumnName = "Application",
			 .exportOrdinal = 300,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::WorkloadPid,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = workloadProcOk,
			 .valueFormat = ::pmon::lin::pcom::fmt::kString,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
		};
		return {system, workload};
	}

	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override
	{
		UpdateWorkloadPaths_(workloadPid);
		EnsureCachedWorkloadComm_(workloadPid);
		OpenIoForBinding_(binding.catalogId);
		StreamProviderBase::ActivateStreamBinding(binding, sink, workloadPid, pollPeriodNs);
	}

	void DeactivateAllBindings() override
	{
		statFile_.Close();
		meminfoFile_.Close();
		cpuinfoFile_.Close();
		statusFile_.Close();
		commFile_.Close();
		meminfoCacheNs_ = 0;
		meminfoCacheContent_.clear();
		cpuHasBaseline_ = false;
		cpuTotalJiffies_ = 0;
		cpuIdleJiffies_ = 0;
		statReadState_ = {};
		meminfoReadState_ = {};
		cpuinfoReadState_ = {};
		statusReadState_ = {};
		StreamProviderBase::DeactivateAllBindings();
	}
protected:
	[[nodiscard]] PollBootstrapKind PollBootstrapKindForBinding_(const ResolvedStreamBinding& binding) const override
	{
		if (binding.catalogId == "#cpu_util_percent") {
			return PollBootstrapKind::DeltaFastPollSequence;
		}
		if (binding.catalogId == "#system_ram_used_bytes" || binding.catalogId == "#swap_used_bytes" ||
			binding.catalogId == "#process_rss_bytes" || binding.catalogId == "#cpu_frequency_ghz") {
			return PollBootstrapKind::ImmediateSample;
		}
		return PollBootstrapKind::None;
	}

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																 WorkloadPid workloadPid) override
	{
		if (binding.catalogId == "#system_ram_total_bytes" || binding.catalogId == "#swap_total_bytes") {
			ReusableTextFile meminfo;
			if (!meminfo.Open(kProcMeminfoPath)) {
				return std::nullopt;
			}
			const auto memContent = meminfo.ReadAll();
			if (!memContent) {
				return std::nullopt;
			}
			if (binding.catalogId == "#system_ram_total_bytes") {
				if (const auto totalKb = ParseMeminfoKbValue(*memContent, "MemTotal")) {
					return msr::EncodeByteCountForFormat(static_cast<double>(*totalKb) * 1024.0,
														 pcom::fmt::kBytesExportGibi);
				}
			} else if (const auto swapTotalKb = ParseMeminfoKbValue(*memContent, "SwapTotal")) {
				return msr::EncodeByteCountForFormat(static_cast<double>(*swapTotalKb) * 1024.0,
													 pcom::fmt::kBytesExportGibi);
			}
			return std::nullopt;
		}
		if (binding.catalogId == "#workload_name") {
			if (!workloadPid) {
				return std::nullopt;
			}
			if (cachedWorkloadCommPid_ == workloadPid && !cachedWorkloadComm_.empty()) {
				return cachedWorkloadComm_;
			}
			if (const auto live = ReadWorkloadComm_(workloadPid)) {
				cachedWorkloadCommPid_ = workloadPid;
				cachedWorkloadComm_ = *live;
				return cachedWorkloadComm_;
			}
			return std::nullopt;
		}
		return std::nullopt;
	}

	void OnBoundWorkloadPidChanged(WorkloadPid workloadPid) override
	{
		statusFile_.Close();
		commFile_.Close();
		UpdateWorkloadPaths_(workloadPid);
		SnapshotWorkloadComm_(workloadPid);
	}
private:
	[[nodiscard]] static std::optional<std::string> ReadWorkloadComm_(WorkloadPid workloadPid)
	{
		if (!workloadPid) {
			return std::nullopt;
		}
		ReusableTextFile comm;
		if (!comm.Open("/proc/" + std::to_string(workloadPid.value) + "/comm")) {
			return std::nullopt;
		}
		const auto line = comm.ReadFirstLine();
		if (!line || line->empty()) {
			return std::nullopt;
		}
		return *line;
	}

	void ClearCachedWorkloadComm_()
	{
		cachedWorkloadComm_.clear();
		cachedWorkloadCommPid_ = WorkloadPid{};
	}

	void SnapshotWorkloadComm_(WorkloadPid workloadPid)
	{
		ClearCachedWorkloadComm_();
		if (const auto comm = ReadWorkloadComm_(workloadPid)) {
			cachedWorkloadCommPid_ = workloadPid;
			cachedWorkloadComm_ = *comm;
		}
	}

	void EnsureCachedWorkloadComm_(WorkloadPid workloadPid)
	{
		if (!workloadPid) {
			return;
		}
		if (cachedWorkloadCommPid_ == workloadPid && !cachedWorkloadComm_.empty()) {
			return;
		}
		SnapshotWorkloadComm_(workloadPid);
	}

	void UpdateWorkloadPaths_(WorkloadPid workloadPid)
	{
		workloadStatusPath_.clear();
		workloadCommPath_.clear();
		if (!workloadPid) {
			ClearCachedWorkloadComm_();
			return;
		}
		const std::string base = "/proc/" + std::to_string(workloadPid.value);
		workloadStatusPath_ = base + "/status";
		workloadCommPath_ = base + "/comm";
	}

	void OpenIoForBinding_(const std::string_view catalogId)
	{
		if (catalogId == "#cpu_util_percent") {
			(void)statFile_.Open(kProcStatPath);
		} else if (catalogId == "#system_ram_used_bytes" || catalogId == "#swap_used_bytes" ||
				   catalogId == "#system_ram_total_bytes" || catalogId == "#swap_total_bytes") {
			(void)meminfoFile_.Open(kProcMeminfoPath);
		} else if (catalogId == "#cpu_frequency_ghz") {
			(void)cpuinfoFile_.Open(kProcCpuinfoPath);
		} else if (catalogId == "#process_rss_bytes" && !workloadStatusPath_.empty()) {
			(void)statusFile_.Open(workloadStatusPath_);
		} else if (catalogId == "#workload_name" && !workloadCommPath_.empty()) {
			(void)commFile_.Open(workloadCommPath_);
		}
	}

	[[nodiscard]] const std::string& MeminfoContentForWake_(uint64_t nowNs)
	{
		if (meminfoCacheNs_ != nowNs) {
			meminfoCacheNs_ = nowNs;
			if (const auto content = meminfoFile_.ReadAll()) {
				meminfoCacheContent_ = *content;
				NotePollSourceReadSuccess(meminfoReadState_);
			} else {
				meminfoCacheContent_.clear();
				NotePollSourceReadFailure(meminfoReadState_,
										  "pmon_proc: failed to read '" + std::string(kProcMeminfoPath) + "'",
										  PollIoAbsenceExpectation::Surprising);
			}
		}
		return meminfoCacheContent_;
	}

	void OnPollStream_(StreamId streamId, uint64_t nowNs) override
	{
		const auto* binding = FindBinding(streamId);
		if (binding == nullptr) {
			return;
		}
		if (binding->catalogId == "#cpu_util_percent") {
			PollCpuUtil_(*binding, nowNs);
		} else if (binding->catalogId == "#system_ram_used_bytes" || binding->catalogId == "#swap_used_bytes") {
			PollMeminfo_(*binding, nowNs);
		} else if (binding->catalogId == "#process_rss_bytes") {
			PollProcessRss_(*binding, nowNs);
		} else if (binding->catalogId == "#cpu_frequency_ghz") {
			PollCpuMhz_(*binding, nowNs);
		}
	}

	void PollCpuUtil_(const ResolvedStreamBinding& binding, uint64_t nowNs)
	{
		const auto statContent = statFile_.ReadAll();
		if (!statContent) {
			NotePollSourceReadFailure(statReadState_, "pmon_proc: failed to read '" + std::string(kProcStatPath) + "'",
									  PollIoAbsenceExpectation::Surprising);
			return;
		}
		NotePollSourceReadSuccess(statReadState_);
		if (const auto jiffies = ParseProcStatAggregateCpu(*statContent)) {
			const uint64_t idle = jiffies->idle + jiffies->iowait;
			const uint64_t total = jiffies->user + jiffies->nice + jiffies->system + idle + jiffies->irq +
								   jiffies->softirq + jiffies->steal;
			if (!cpuHasBaseline_) {
				cpuTotalJiffies_ = total;
				cpuIdleJiffies_ = idle;
				cpuHasBaseline_ = true;
			} else {
				const uint64_t deltaTotal = total - cpuTotalJiffies_;
				const uint64_t deltaIdle = idle - cpuIdleJiffies_;
				cpuTotalJiffies_ = total;
				cpuIdleJiffies_ = idle;
				if (deltaTotal > 0) {
					const double busy = static_cast<double>(deltaTotal - deltaIdle);
					const double util = (busy / static_cast<double>(deltaTotal)) * 100.0;
					EmitMeasurement(binding.streamId, TimestampNs{nowNs}, util);
				}
			}
		}
	}

	void PollMeminfo_(const ResolvedStreamBinding& binding, uint64_t nowNs)
	{
		const std::string& memContent = MeminfoContentForWake_(nowNs);
		if (binding.catalogId == "#system_ram_used_bytes") {
			const auto totalKb = ParseMeminfoKbValue(memContent, "MemTotal");
			const auto availKb = ParseMeminfoKbValue(memContent, "MemAvailable");
			if (totalKb && availKb) {
				const double usedKb = static_cast<double>(*totalKb) - static_cast<double>(*availKb);
				if (usedKb >= 0.0) {
					EmitMeasurement(binding.streamId, TimestampNs{nowNs},
									msr::EncodeByteCountForFormat(usedKb * 1024.0, pcom::fmt::kBytesExportGibi));
				}
			}
		} else if (binding.catalogId == "#swap_used_bytes") {
			const auto swapTotalKb = ParseMeminfoKbValue(memContent, "SwapTotal");
			const auto swapFreeKb = ParseMeminfoKbValue(memContent, "SwapFree");
			if (swapTotalKb && swapFreeKb) {
				const double usedKb = static_cast<double>(*swapTotalKb) - static_cast<double>(*swapFreeKb);
				if (usedKb >= 0.0) {
					EmitMeasurement(binding.streamId, TimestampNs{nowNs},
									msr::EncodeByteCountForFormat(usedKb * 1024.0, pcom::fmt::kBytesExportGibi));
				}
			}
		}
	}

	void PollProcessRss_(const ResolvedStreamBinding& binding, uint64_t nowNs)
	{
		const auto statusContent = statusFile_.ReadAll();
		if (!statusContent) {
			if (!workloadStatusPath_.empty()) {
				NotePollSourceReadFailure(statusReadState_, "pmon_proc: failed to read '" + workloadStatusPath_ + "'");
			}
			return;
		}
		NotePollSourceReadSuccess(statusReadState_);
		if (const auto rssKb = ParseProcStatusVmRssKb(*statusContent)) {
			EmitMeasurement(
				binding.streamId, TimestampNs{nowNs},
				msr::EncodeByteCountForFormat(static_cast<double>(*rssKb) * 1024.0, pcom::fmt::kBytesExportGibi));
		}
	}

	void PollCpuMhz_(const ResolvedStreamBinding& binding, uint64_t nowNs)
	{
		const auto cpuinfoContent = cpuinfoFile_.ReadAll();
		if (!cpuinfoContent) {
			NotePollSourceReadFailure(cpuinfoReadState_,
									  "pmon_proc: failed to read '" + std::string(kProcCpuinfoPath) + "'",
									  PollIoAbsenceExpectation::Surprising);
			return;
		}
		NotePollSourceReadSuccess(cpuinfoReadState_);
		if (const auto avgMhz = ParseCpuinfoAvgMhz(*cpuinfoContent)) {
			// Export GHz for Windows PresentMon 2.3.1 CPUFrequency column compatibility.
			EmitMeasurement(binding.streamId, TimestampNs{nowNs}, *avgMhz / 1000.0);
		}
	}

	std::string workloadStatusPath_;
	std::string workloadCommPath_;
	WorkloadPid cachedWorkloadCommPid_{};
	std::string cachedWorkloadComm_;
	ReusableTextFile statFile_;
	ReusableTextFile meminfoFile_;
	ReusableTextFile cpuinfoFile_;
	ReusableTextFile statusFile_;
	ReusableTextFile commFile_;
	uint64_t meminfoCacheNs_ = 0;
	std::string meminfoCacheContent_;
	uint64_t cpuTotalJiffies_ = 0;
	uint64_t cpuIdleJiffies_ = 0;
	bool cpuHasBaseline_ = false;
	PollSourceReadState statReadState_{};
	PollSourceReadState meminfoReadState_{};
	PollSourceReadState cpuinfoReadState_{};
	PollSourceReadState statusReadState_{};
};
} // namespace

namespace {
const bool kRegisterProcProvider = [] {
	msr::RegisterPrimaryStreamProvider(
		10, [](msr::PollScheduler& pollScheduler) { return std::make_unique<ProcStreamProvider>(pollScheduler); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::proc

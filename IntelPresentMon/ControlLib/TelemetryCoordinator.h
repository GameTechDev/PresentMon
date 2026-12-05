// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT
#pragma once

#include "../PresentMonService/MetricUse.h"
#include "TelemetryProvider.h"
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmon::ipc
{
    class ServiceComms;
    class TelemetryMap;
}

namespace pmon::tel
{
    class TelemetryCoordinator
    {
    public:
        // Maps each logical GPU device id to a key identifying the physical adapter: vendor plus
        // LUID, else vendor plus PCI bus and PCI device/subsystem ids. Used to keep ids stable
        // across coordinator rebuilds.
        using DeviceIdentity = std::unordered_map<uint32_t, std::string>;
        // Constructs all known concrete providers, correlates logical devices,
        // and builds metric polling routes.
        // mockWithoutGpuIdentity: the mock GPU reports no LUID or PCI bus (testing only)
        explicit TelemetryCoordinator(uint32_t pollRateMs, bool enableMockTelemetry = false,
            bool mockWithoutGpuIdentity = false);
        // Registers logical CPU/GPU devices and per-device routed capabilities with IPC.
        void RegisterDevicesToIpc(ipc::ServiceComms& comms) const;
        // Populates available static data into IPC device stores.
        void PopulateStaticsToIpc(ipc::ServiceComms& comms) const;
        // Captures the identity of the current logical GPU devices. Returns nullopt if any GPU
        // cannot be identified reliably (no LUID or PCI bus, or two GPUs with the same identity):
        // a rebuilt coordinator could then not be matched to these devices, so it must not be
        // released.
        std::optional<DeviceIdentity> GetDeviceIdentity() const;
        // Renumbers logical GPU devices to the ids they had in a previous coordinator (as
        // registered with IPC). GPU ordering can change between builds (e.g. sustained power
        // limit changed), so ids must not be assumed stable. Only a device whose identity exactly
        // matches one registered device is kept; any other device is dropped rather than risk
        // writing its telemetry under another GPU's id.
        void RemapToDeviceIdentity(const DeviceIdentity& original);
        // True for metrics that are populated to IPC once and never polled.
        static bool IsStaticMetric(PM_METRIC metricId) noexcept;
        // Returns aggregate availability across all routed logical devices.
        ipc::MetricCapabilities GetAvailability() const;
        // Broadcasts requested active telemetry polling cadence to providers that need it.
        void SetPollRate(uint32_t pollRateMs);
        // Broadcasts current routed metric interest to providers that need active configuration.
        void SetMetricUse(const svc::DeviceMetricUse& metricUse);
        // Polls routed telemetry metrics and pushes samples directly to IPC rings.
        size_t PollToIpc(const svc::DeviceMetricUse& metricUse,
            ipc::ServiceComms& comms) const;

    private:
        // types
        struct ProviderDevice_
        {
            std::weak_ptr<TelemetryProvider> pProvider;
            uint32_t providerDeviceId;
        };
        struct LogicalDevice_
        {
            uint32_t logicalDeviceId = 0;
            std::vector<ProviderDevice_> providerDevices;
            // maps metrics to an index into providerDevices
            std::unordered_map<PM_METRIC, uint32_t> routes;
        };
        struct GpuMemoryOrderingInfo_
        {
            bool hasValue = false;
            uint64_t value = 0;
        };
        struct GpuPowerOrderingInfo_
        {
            bool hasValue = false;
            double value = 0.0;
        };
        // functions
        void TryCreateConcreteProviders_();
        void BuildLogicalDevicesAndRoutes_();
        void ReassignGpuLogicalDeviceIdsByMemorySize_();
        std::optional<std::string> MakeDeviceIdentityKey_(const LogicalDevice_& logicalDevice) const;
        GpuMemoryOrderingInfo_ QueryGpuMemorySize_(const LogicalDevice_& logicalDevice) const;
        GpuPowerOrderingInfo_ QueryGpuSustainedPowerLimit_(const LogicalDevice_& logicalDevice) const;
        // Maps provider devices to existing logical devices, resolving unique matches from
        // strongest to weakest evidence. Unresolved ambiguous devices remain separate.
        std::unordered_map<ProviderDeviceId, uint32_t> ResolveMergeTargets_(
            const TelemetryProvider& provider,
            const ProviderCapabilityMap& capabilityMap) const;
        FingerprintMatchStrength GetLogicalDeviceMatchStrength_(
            const TelemetryProvider& provider,
            const LogicalDevice_& logicalDevice,
            const TelemetryDeviceFingerprint& fingerprint) const;
        LogicalDevice_& GetOrCreateLogicalDevice_(
            const TelemetryDeviceFingerprint& fingerprint,
            std::optional<uint32_t> mergeTarget);
        TelemetryDeviceFingerprint ResolveLogicalDeviceFingerprint_(const LogicalDevice_& logicalDevice) const;
        ipc::MetricCapabilities BuildMergedDeviceAvailability_(const LogicalDevice_& logicalDevice) const;
        static void PushValueToTelemetryMap_(
            ipc::TelemetryMap& telemetryMap,
            PM_METRIC metricId,
            uint32_t arrayIndex,
            const TelemetryMetricValue& value,
            uint64_t qpc);
        TelemetryMetricValue PollMetricForRoute_(
            const LogicalDevice_& logicalDevice,
            PM_METRIC metricId,
            uint32_t arrayIndex,
            int64_t requestQpc) const;
        // data
        std::vector<std::shared_ptr<TelemetryProvider>> providerPtrs_;
        std::unordered_map<uint32_t, LogicalDevice_> logicalDevicesById_;
        uint32_t nextLogicalDeviceId_ = 1;
        uint32_t pollRateMs_ = 1000;
        bool enableMockTelemetry_ = false;
        bool mockWithoutGpuIdentity_ = false;
    };
}

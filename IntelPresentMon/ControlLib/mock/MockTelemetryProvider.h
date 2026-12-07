// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT
#pragma once

#include "../TelemetryProvider.h"

#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace pmon::tel::mock
{
    inline constexpr const char* kMockGpuDeviceName = "PresentMon Mock GPU";
    inline constexpr const char* kMockSystemDeviceName = "PresentMon Mock System";
    inline constexpr uint32_t kMockGpuFanArraySize = 3;
    inline constexpr uint32_t kMockCoreTempArraySize = 5;
    inline constexpr double kMockTwoPi = 6.283185307179586;
    inline constexpr double kMockSinePeriodSec = 5.0;
    inline constexpr double kMockSinePhasePerIndex = 0.2;
    inline constexpr double kMockSpikePeriodSec = 19.0;
    inline constexpr double kMockSpikeDurationSec = 0.25;

    inline double ComputeSpikingSineSample(double timeSec)
    {
        if (std::fmod(timeSec, kMockSpikePeriodSec) < kMockSpikeDurationSec) {
            return 100.0;
        }
        return 5.0 + 5.0 * std::sin(kMockTwoPi * timeSec / kMockSinePeriodSec);
    }

    class MockTelemetryProvider : public TelemetryProvider
    {
    public:
        // withoutGpuIdentity: the mock GPU reports no LUID or PCI bus, as some real providers do
        // when their adapter lookup fails (for testing the never-released coordinator path)
        explicit MockTelemetryProvider(bool withoutGpuIdentity = false);
        ~MockTelemetryProvider() override = default;
        ProviderCapabilityMap GetCaps() override;
        const TelemetryDeviceFingerprint& GetFingerPrint(ProviderDeviceId providerDeviceId) const override;
        TelemetryMetricValue PollMetric(
            ProviderDeviceId providerDeviceId,
            PM_METRIC metricId,
            uint32_t arrayIndex,
            int64_t requestQpc) override;

    private:
        struct DeviceState_
        {
            ProviderDeviceId providerDeviceId = 0;
            TelemetryDeviceFingerprint fingerprint{};
            ipc::MetricCapabilities caps{};
        };

        static double ComputeSineSample_(int64_t requestQpc, uint32_t arrayIndex);
        static double ComputeSpikeSample_(int64_t requestQpc);

        std::unordered_map<ProviderDeviceId, DeviceState_> devicesById_{};
    };
}

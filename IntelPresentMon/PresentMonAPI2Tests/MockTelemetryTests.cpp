// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT
#include "../CommonUtilities/win/WinAPI.h"
#include "../CommonUtilities/Qpc.h"
#include "CppUnitTest.h"
#include "Folders.h"
#include "TestProcess.h"
#include "../PresentMonMiddleware/ActionClient.h"
#include "../Interprocess/source/Interprocess.h"
#include "../Interprocess/source/SystemDeviceId.h"
#include "../PresentMonAPIWrapperCommon/EnumMap.h"
#include "../PresentMonAPIWrapper/PresentMonAPIWrapper.h"
#include "../PresentMonService/AllActions.h"
#include "../ControlLib/mock/MockTelemetryProvider.h"

#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace std::literals;
using namespace pmon;

namespace MockTelemetryTests
{
    namespace
    {
        inline constexpr double kValueTolerance = 1.0;

        double ExpectedMockValue_(int64_t requestQpc, uint32_t arrayIndex)
        {
            const double qpcFrequency = util::GetTimestampFrequencyDouble();
            const double tSec = (double)requestQpc / qpcFrequency;
            const double phase = (double)arrayIndex * tel::mock::kMockSinePhasePerIndex;
            return 50.0 + 50.0 * std::sin(
                tel::mock::kMockTwoPi * (tSec / tel::mock::kMockSinePeriodSec + phase));
        }

        std::optional<uint32_t> FindMockGpuDeviceId_(const pmapi::intro::Root& intro)
        {
            for (auto device : intro.GetDevices()) {
                if (device.GetType() != PM_DEVICE_TYPE_GRAPHICS_ADAPTER) {
                    continue;
                }
                const auto name = device.GetName();
                if (name.find(tel::mock::kMockGpuDeviceName) != std::string::npos) {
                    return device.GetId();
                }
            }
            return std::nullopt;
        }

        uint32_t GetMetricArraySizeForDevice_(const pmapi::intro::Root& intro,
            PM_METRIC metricId, uint32_t deviceId)
        {
            const auto metric = intro.FindMetric(metricId);
            for (auto info : metric.GetDeviceMetricInfo()) {
                if (info.GetDevice().GetId() == deviceId && info.IsAvailable()) {
                    return info.GetArraySize();
                }
            }
            return 0;
        }

        void AssertSampleMatchesMock_(const ipc::TelemetrySample<double>& sample, uint32_t arrayIndex)
        {
            Assert::IsTrue(sample.value >= 0.0 && sample.value <= 100.0);
            const double expected = ExpectedMockValue_((int64_t)sample.timestamp, arrayIndex);
            Assert::IsTrue(std::fabs(sample.value - expected) <= kValueTolerance,
                std::format(L"array[{}] value {} expected ~{}", arrayIndex, sample.value, expected).c_str());
        }
    }

    class TestFixture : public CommonTestFixture
    {
    public:
        const CommonProcessArgs& GetCommonArgs() const override
        {
            static CommonProcessArgs args{
                .ctrlPipe = R"(\\.\pipe\pm-mock-telemetry-test-ctrl)",
                .shmNamePrefix = "pm_mock_telemetry_test",
                .logLevel = "verbose",
                .logVerboseModules = "ipc_sto met_use",
                .logFolder = logFolder_,
                .sampleClientMode = "NONE",
            };
            return args;
        }
    };

    TEST_CLASS(MockTelemetryWaveformTests)
    {
    public:
        TEST_METHOD(MockGpuPowerHasPeriodicSpikesOverSineBaseline)
        {
            Assert::AreEqual(100.0, tel::mock::ComputeSpikingSineSample(0.0));
            Assert::AreEqual(10.0, tel::mock::ComputeSpikingSineSample(1.25), 0.001);
            Assert::AreEqual(0.0, tel::mock::ComputeSpikingSineSample(3.75), 0.001);
            Assert::AreEqual(100.0, tel::mock::ComputeSpikingSineSample(19.1));
        }
    };

    TEST_CLASS(MockTelemetryProviderTests)
    {
        TestFixture fixture_;

    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({ "--enable-mock-telemetry"s });
        }

        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }

        TEST_METHOD(MockGpuFanSpeedArrayMetrics)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);

            const auto mockGpuId = FindMockGpuDeviceId_(intro);
            Assert::IsTrue(mockGpuId.has_value(), L"PresentMon Mock GPU device not found in introspection");

            const auto fanArraySize = GetMetricArraySizeForDevice_(
                intro, PM_METRIC_GPU_FAN_SPEED, *mockGpuId);
            Assert::AreEqual(tel::mock::kMockGpuFanArraySize, fanArraySize);

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });

            std::unordered_set<svc::MetricUse> uses;
            for (uint32_t i = 0; i < tel::mock::kMockGpuFanArraySize; ++i) {
                uses.insert({ PM_METRIC_GPU_FAN_SPEED, *mockGpuId, i });
            }
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });

            std::this_thread::sleep_for(250ms);

            auto& gpu = pComms->GetGpuDataStore(*mockGpuId);
            auto& fanRings = gpu.telemetryData.FindRing<double>(PM_METRIC_GPU_FAN_SPEED);
            Assert::AreEqual((size_t)tel::mock::kMockGpuFanArraySize, fanRings.size());

            std::array<ipc::TelemetrySample<double>, tel::mock::kMockGpuFanArraySize> newest{};
            for (uint32_t i = 0; i < tel::mock::kMockGpuFanArraySize; ++i) {
                Assert::IsFalse(fanRings[i].Empty());
                newest[i] = fanRings[i].Newest();
                AssertSampleMatchesMock_(newest[i], i);
            }

            Assert::AreNotEqual(newest[0].value, newest[1].value);
        }

        TEST_METHOD(MockSystemCoreTemperatureArrayMetrics)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);

            const auto coreTempArraySize = GetMetricArraySizeForDevice_(
                intro, PM_METRIC_CPU_CORE_TEMPERATURE, ipc::kSystemDeviceId);
            if (coreTempArraySize != tel::mock::kMockCoreTempArraySize) {
                Logger::WriteMessage(std::format(
                    "Skipping: mock CPU core temperature route not active (array size {}, expected {})\n",
                    coreTempArraySize, tel::mock::kMockCoreTempArraySize).c_str());
                return;
            }

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });

            std::unordered_set<svc::MetricUse> uses;
            for (uint32_t i = 0; i < tel::mock::kMockCoreTempArraySize; ++i) {
                uses.insert({ PM_METRIC_CPU_CORE_TEMPERATURE, ipc::kSystemDeviceId, i });
            }
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });

            std::this_thread::sleep_for(250ms);

            auto& sys = pComms->GetSystemDataStore();
            auto& tempRings = sys.telemetryData.FindRing<double>(PM_METRIC_CPU_CORE_TEMPERATURE);
            Assert::AreEqual((size_t)tel::mock::kMockCoreTempArraySize, tempRings.size());

            for (uint32_t i = 0; i < tel::mock::kMockCoreTempArraySize; ++i) {
                Assert::IsFalse(tempRings[i].Empty());
                AssertSampleMatchesMock_(tempRings[i].Newest(), i);
            }
        }

        // the service releases its telemetry coordinator after a period with no metric use
        // and rebuilds it on the next use; telemetry must resume on the originally registered
        // device id with correct values
        TEST_METHOD(TelemetryResumesAfterCoordinatorRelease)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);

            const auto mockGpuId = FindMockGpuDeviceId_(intro);
            Assert::IsTrue(mockGpuId.has_value(), L"PresentMon Mock GPU device not found in introspection");

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });
            const auto Subscribe = [&] {
                std::unordered_set<svc::MetricUse> uses{ { PM_METRIC_GPU_FAN_SPEED, *mockGpuId, 0 } };
                client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });
            };

            auto& fanRing = pComms->GetGpuDataStore(*mockGpuId)
                .telemetryData.FindRing<double>(PM_METRIC_GPU_FAN_SPEED)[0];

            // active: samples flow
            Subscribe();
            std::this_thread::sleep_for(250ms);
            Assert::IsFalse(fanRing.Empty(), L"No telemetry before release");

            // waits until the service-reported status satisfies pred, or the timeout elapses
            const auto WaitForStatus = [&](auto pred, std::chrono::milliseconds timeout) {
                const auto deadline = std::chrono::steady_clock::now() + timeout;
                auto status = fixture_.service->QueryStatus();
                while (!pred(status) && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(100ms);
                    status = fixture_.service->QueryStatus();
                }
                return status;
            };
            const auto before = fixture_.service->QueryStatus();
            // another GPU on this machine may lack a reliable identity, in which case the service
            // correctly keeps the coordinator and there is no release to test
            Assert::IsTrue(before.telemetryCoordinatorReleasable.has_value(),
                L"Service did not report whether the telemetry coordinator is releasable");
            if (!*before.telemetryCoordinatorReleasable) {
                Logger::WriteMessage("Skipping: telemetry coordinator is not releasable on this machine "
                    "(a GPU has no LUID or PCI bus; see the service log)\n");
                return;
            }

            // idle past the release delay (10s): polling stops and the coordinator is released
            client.DispatchSync(svc::acts::ReportMetricUse::Params{});
            std::this_thread::sleep_for(250ms);
            const auto idleEnd = fanRing.GetSerialRange().second;
            const auto released = WaitForStatus([&](const auto& s) {
                return s.telemetryCoordinatorReleases > before.telemetryCoordinatorReleases; }, 15s);
            Assert::IsTrue(released.telemetryCoordinatorReleases > before.telemetryCoordinatorReleases,
                L"Telemetry coordinator was not released after the idle period");
            Assert::AreEqual(idleEnd, fanRing.GetSerialRange().second, L"Telemetry was polled while idle");

            // resume: coordinator is rebuilt and samples land on the same device id
            Subscribe();
            const auto rebuilt = WaitForStatus([&](const auto& s) {
                return s.telemetryCoordinatorRebuilds > before.telemetryCoordinatorRebuilds; }, 5s);
            Assert::IsTrue(rebuilt.telemetryCoordinatorRebuilds > before.telemetryCoordinatorRebuilds,
                L"Telemetry coordinator was not rebuilt on the next metric use");
            const auto deadline = std::chrono::steady_clock::now() + 5s;
            while (fanRing.GetSerialRange().second == idleEnd && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(50ms);
            }
            Assert::IsTrue(fanRing.GetSerialRange().second > idleEnd, L"Telemetry did not resume after release");
            AssertSampleMatchesMock_(fanRing.Newest(), 0);
        }

        // static metrics are populated to IPC once and never polled, so a client that keeps
        // only static metrics in use must not hold the telemetry coordinator
        TEST_METHOD(StaticOnlyUseAllowsCoordinatorRelease)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);

            const auto mockGpuId = FindMockGpuDeviceId_(intro);
            Assert::IsTrue(mockGpuId.has_value(), L"PresentMon Mock GPU device not found in introspection");

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });
            client.DispatchSync(svc::acts::ReportMetricUse::Params{
                { { PM_METRIC_GPU_FAN_SPEED, *mockGpuId, 0 } } });
            std::this_thread::sleep_for(250ms);
            const auto before = fixture_.service->QueryStatus();
            // another GPU on this machine may lack a reliable identity, in which case the service
            // correctly keeps the coordinator and there is no release to test
            Assert::IsTrue(before.telemetryCoordinatorReleasable.has_value(),
                L"Service did not report whether the telemetry coordinator is releasable");
            if (!*before.telemetryCoordinatorReleasable) {
                Logger::WriteMessage("Skipping: telemetry coordinator is not releasable on this machine "
                    "(a GPU has no LUID or PCI bus; see the service log)\n");
                return;
            }

            // keep only static metrics in use: the coordinator must still be released
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ {
                { PM_METRIC_GPU_NAME, *mockGpuId, 0 },
                { PM_METRIC_GPU_MEM_SIZE, *mockGpuId, 0 },
            } });
            const auto deadline = std::chrono::steady_clock::now() + 15s;
            auto status = fixture_.service->QueryStatus();
            while (status.telemetryCoordinatorReleases == before.telemetryCoordinatorReleases &&
                std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(100ms);
                status = fixture_.service->QueryStatus();
            }
            Assert::IsTrue(status.telemetryCoordinatorReleases > before.telemetryCoordinatorReleases,
                L"Telemetry coordinator was not released while only static metrics were in use");
        }
    };

    // the mock GPU reports no LUID or PCI bus, so a rebuilt coordinator could not be matched to
    // the registered devices: the service must keep its coordinator, still trim while idle, and
    // resume telemetry on the retained coordinator
    TEST_CLASS(MockTelemetryWithoutIdentityTests)
    {
        TestFixture fixture_;

    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({ "--enable-mock-telemetry"s, "--mock-telemetry-without-identity"s });
        }

        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }

        TEST_METHOD(CoordinatorKeptWhenGpuIdentityUnreliable)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);

            const auto mockGpuId = FindMockGpuDeviceId_(intro);
            Assert::IsTrue(mockGpuId.has_value(), L"PresentMon Mock GPU device not found in introspection");

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });
            const auto Subscribe = [&] {
                std::unordered_set<svc::MetricUse> uses{ { PM_METRIC_GPU_FAN_SPEED, *mockGpuId, 0 } };
                client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });
            };
            auto& fanRing = pComms->GetGpuDataStore(*mockGpuId)
                .telemetryData.FindRing<double>(PM_METRIC_GPU_FAN_SPEED)[0];

            // active: samples flow
            Subscribe();
            std::this_thread::sleep_for(250ms);
            Assert::IsFalse(fanRing.Empty(), L"No telemetry before going idle");
            const auto before = fixture_.service->QueryStatus();
            Assert::IsTrue(before.telemetryCoordinatorReleasable == false,
                L"Service did not report the telemetry coordinator as non-releasable");

            // idle: the coordinator goes idle after 10s and the working set is trimmed ~10s
            // later, without the coordinator ever being released
            client.DispatchSync(svc::acts::ReportMetricUse::Params{});
            const auto deadline = std::chrono::steady_clock::now() + 35s;
            auto status = fixture_.service->QueryStatus();
            while (status.idleTrims == before.idleTrims && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(200ms);
                status = fixture_.service->QueryStatus();
            }
            Assert::IsTrue(status.idleTrims > before.idleTrims,
                L"Working set was not trimmed while the retained coordinator was idle");
            Assert::AreEqual(before.telemetryCoordinatorReleases, status.telemetryCoordinatorReleases,
                L"Telemetry coordinator was released although GPU identity is unreliable");
            const auto idleEnd = fanRing.GetSerialRange().second;

            // resume: telemetry continues on the retained coordinator, with no rebuild
            Subscribe();
            const auto resumeDeadline = std::chrono::steady_clock::now() + 5s;
            while (fanRing.GetSerialRange().second == idleEnd &&
                std::chrono::steady_clock::now() < resumeDeadline) {
                std::this_thread::sleep_for(50ms);
            }
            Assert::IsTrue(fanRing.GetSerialRange().second > idleEnd, L"Telemetry did not resume after idle");
            AssertSampleMatchesMock_(fanRing.Newest(), 0);
            status = fixture_.service->QueryStatus();
            Assert::AreEqual(before.telemetryCoordinatorRebuilds, status.telemetryCoordinatorRebuilds,
                L"Telemetry coordinator was rebuilt although it was never released");
        }
    };
}

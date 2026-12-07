// Copyright (C) 2022-2023 Intel Corporation
// SPDX-License-Identifier: MIT
#include "../CommonUtilities/win/WinAPI.h"
#include "../CommonUtilities/win/Handle.h"
#include "../CommonUtilities/win/Privileges.h"
#include <psapi.h>
#include "../CommonUtilities/Env.h"
#include "../CommonUtilities/PrecisionWaiter.h"
#include "CppUnitTest.h"
#include "FirstFrameWait.h"
#include "GpuMetricSelection.h"
#include "StatusComparison.h"
#include "TestProcess.h"
#include "ThreadInspection.h"
#include <string>
#include <ranges>
#include <fstream>
#include <map>
#include <unordered_set>
#include <vector>
#include "Folders.h"
#include "JobManager.h"
#include "../CommonUtilities/test/MachineExpectations.h"

#include "../PresentMonMiddleware/ActionClient.h"
#include "../Interprocess/source/Interprocess.h"
#include "../Interprocess/source/ViewedDataSegment.h"
#include "../Interprocess/source/SystemDeviceId.h"
#include "../PresentMonAPIWrapperCommon/EnumMap.h"
#include "../PresentMonAPIWrapper/PresentMonAPIWrapper.h"
#include "../PresentMonAPIWrapper/FixedQuery.h"
#include "../PresentMonService/AllActions.h"

#include <boost/interprocess/mapped_region.hpp>
#include <boost/interprocess/windows_shared_memory.hpp>

#include <atomic>
#include <format>
#include <thread>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
namespace vi = std::views;
namespace rn = std::ranges;
using namespace std::literals;
using namespace pmon;
namespace machine = pmon::util::test;

namespace InterimBroadcasterTests
{
    static void AssertSegmentRejectsWrite_(const std::string& segmentName)
    {
        ipc::bip::windows_shared_memory readOnlyShm{
            ipc::bip::open_only,
            segmentName.c_str(),
            ipc::bip::read_only
        };
        ipc::bip::mapped_region readOnlyRegion{ readOnlyShm, ipc::bip::read_only };
        Assert::IsTrue(readOnlyRegion.get_address() != nullptr);

        Assert::ExpectException<std::exception>([&] {
            ipc::bip::windows_shared_memory readWriteShm{
                ipc::bip::open_only,
                segmentName.c_str(),
                ipc::bip::read_write
            };
            ipc::bip::mapped_region readWriteRegion{ readWriteShm, ipc::bip::read_write };
            auto pData = static_cast<volatile char*>(readWriteRegion.get_address());
            *pData = *pData;
        });
    }

    static std::string GetVendorName_(const pmapi::intro::Root& intro, PM_DEVICE_VENDOR vendor)
    {
        return intro.FindEnumKey(PM_ENUM_DEVICE_VENDOR, (int)vendor).GetName();
    }

    static std::string DumpRing_(const ipc::SampleHistoryRing<double>& ring, size_t maxSamples = 8)
    {
        std::ostringstream oss;
        const auto [first, last] = ring.GetSerialRange();
        const size_t count = last - first;

        oss << "serial range [" << first << ", " << last << "), count=" << count << "\n";

        if (count == 0) {
            return oss.str();
        }

        const size_t n = (count < maxSamples) ? count : maxSamples;
        for (size_t i = 0; i < n; ++i) {
            const auto& s = ring.At(first + i);
            oss << "  [" << (first + i) << "] ts=" << s.timestamp << " val=" << s.value << "\n";
        }

        if (count > n) {
            oss << "  ...\n";
            const auto& sLast = ring.At(last - 1);
            oss << "  [" << (last - 1) << "] ts=" << sLast.timestamp << " val=" << sLast.value << "\n";
        }

        // Try to include Newest() summary for debugging
        try {
            const auto& newest = ring.Newest();
            oss << "newest: ts=" << newest.timestamp << " val=" << newest.value << "\n";
        }
        catch (...) {
            // If Newest() throws on empty in some impls, ignore here.
        }

        return oss.str();
    }

    static bool IsMetricAvailableForDevice_(const pmapi::intro::Root& intro,
        PM_METRIC metricId, uint32_t deviceId, uint32_t arrayIndex = 0)
    {
        const auto metric = intro.FindMetric(metricId);
        for (auto info : metric.GetDeviceMetricInfo()) {
            if (info.GetDevice().GetId() != deviceId) {
                continue;
            }
            return info.IsAvailable() && info.GetArraySize() > arrayIndex;
        }
        return false;
    }

    class TestFixture : public CommonTestFixture
    {
    public:
        const CommonProcessArgs& GetCommonArgs() const override
        {
            static CommonProcessArgs args{
                .ctrlPipe = R"(\\.\pipe\pm-intbroad-test-ctrl)",
                .shmNamePrefix = "pm_intbroad_test",
                .logLevel = "verbose",
                .logVerboseModules = "ipc_sto met_use",
                .logFolder = logFolder_,
                .sampleClientMode = "NONE",
            };
            return args;
        }
    };

    TEST_CLASS(CommonFixtureTests)
    {
        TestFixture fixture_;

    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // verify service lifetime and status command functionality
        TEST_METHOD(ServiceStatusTest)
        {
            // verify initial status
            const auto status = fixture_.service->QueryStatus();
            Assert::AreEqual(0ull, status.trackedPids.size());
            Assert::AreEqual(0ull, status.frameStorePids.size());
            Assert::AreEqual(16u, status.telemetryPeriodMs);
            Assert::IsFalse((bool)status.etwFlushPeriodMs);
        }
        // verify action system can connect
        TEST_METHOD(ActionConnect)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            Assert::IsFalse(client.GetShmPrefix().empty());
            // there is a bit of a race condition on creating a service, immediately connecting
            // and then immediately terminating it via the test control module
            // not a concern for normal operation and is entirely synthetic; don't waste
            // effort on trying to rework this, just add a little wait for odd tests like this
            std::this_thread::sleep_for(150ms);
        }
        // verify comms work with introspection (no wrapper)
        TEST_METHOD(IntrospectionConnect)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            auto pIntro = pComms->GetIntrospectionRoot();
            Assert::AreEqual(13ull, pIntro->pEnums->size);
            auto pEnum = static_cast<const PM_INTROSPECTION_ENUM*>(pIntro->pEnums->pData[0]);
            Assert::AreEqual("PM_STATUS", pEnum->pSymbol->pData);
        }
        TEST_METHOD(IntrospectionSegmentRejectsWrite)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            const ipc::ShmNamer namer{ client.GetShmPrefix(), client.GetShmSalt() };
            AssertSegmentRejectsWrite_(namer.MakeIntrospectionName());
        }
    };

    TEST_CLASS(SystemStoreTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // trying to use a store without reporting use
        TEST_METHOD(NoReport)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // acquire introspection with enhanced wrapper interface
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) {delete p; } };
            pmapi::EnumMap::Refresh(intro);
            auto pMetricMap = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC);

            // set telemetry period so we have a known baseline
            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });

            // get the store containing system-wide telemetry (cpu etc.)
            auto& sys = pComms->GetSystemDataStore();
            for (auto&& [met, r] : sys.telemetryData.Rings()) {
                Logger::WriteMessage(std::format(" TeleRing@{}\n", pMetricMap->at(met).narrowName).c_str());
                // TODO: understand the disconnect between CPU Core Utility showing up here
                // and not showing up in the UI (update: it is blacklisted manually in UI introspection)
            }
            Assert::AreEqual(2ull, (size_t)rn::distance(sys.telemetryData.Rings()));

            // allow warm-up period
            std::this_thread::sleep_for(650ms);

            if (IsMetricAvailableForDevice_(intro, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId)) {
                // we expect 0 data point in the rings for the system since it does not populate on init
                Assert::AreEqual(0ull, sys.telemetryData.FindRing<double>(PM_METRIC_CPU_UTILIZATION).at(0).Size());
            }
        }
        // static store
        TEST_METHOD(StaticData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            // get the store containing system-wide telemetry (cpu etc.)
            auto& sys = pComms->GetSystemDataStore();
            machine::MeasurementSet measurements{ "InterimBroadcasterTests.SystemStoreTests.StaticData" };
            measurements.AddSystem("PM_METRIC_CPU_VENDOR", GetVendorName_(intro, sys.statics.cpuVendor));
            measurements.AddSystem("PM_METRIC_CPU_NAME", sys.statics.cpuName.c_str());
            measurements.AddSystem("PM_METRIC_CPU_POWER_LIMIT", sys.statics.cpuPowerLimit);
            measurements.AppendToSharedFile();

            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
        }
        TEST_METHOD(SystemStoreRejectsWrite)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            const ipc::ShmNamer namer{ client.GetShmPrefix(), client.GetShmSalt() };
            (void)pComms->GetSystemDataStore();
            AssertSegmentRejectsWrite_(namer.MakeSystemName());
        }
        // polled store
        TEST_METHOD(PolledData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // acquire introspection with enhanced wrapper interface
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) {delete p; } };
            pmapi::EnumMap::Refresh(intro);
            auto pMetricMap = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC);

            // set telemetry period so we have a known baseline
            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });

            // get the store containing system-wide telemetry (cpu etc.)
            auto& sys = pComms->GetSystemDataStore();
            for (auto&& [met, r] : sys.telemetryData.Rings()) {
                Logger::WriteMessage(std::format(" TeleRing@{}\n", pMetricMap->at(met).narrowName).c_str());
                // TODO: understand the disconnect between CPU Core Utility showing up here
                // and not showing up in the UI (update: it is blacklisted manually in UI introspection)
            }
            Assert::AreEqual(2ull, (size_t)rn::distance(sys.telemetryData.Rings()));

            // update server with metric/device usage information
            // this will trigger system telemetry collection
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ {
                { PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId, 0 },
                { PM_METRIC_CPU_FREQUENCY, ipc::kSystemDeviceId, 0 },
            } });

            // allow warm-up period
            std::this_thread::sleep_for(150ms);

            // check that we have data for frequency and utilization
            std::vector<ipc::TelemetrySample<double>> utilizSamples;
            std::vector<ipc::TelemetrySample<double>> freqSamples;
            machine::MeasurementSet measurements{ "InterimBroadcasterTests.SystemStoreTests.PolledData" };
            for (int i = 0; i < 10; i++) {
                std::this_thread::sleep_for(250ms);
                {
                    constexpr auto m = PM_METRIC_CPU_UTILIZATION;
                    if (!IsMetricAvailableForDevice_(intro, m, ipc::kSystemDeviceId)) {
                        measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_UTILIZATION");
                    }
                    else {
                        auto& rings = sys.telemetryData.FindRing<double>(m);
                        auto& r = rings[0];
                        if (r.Empty()) {
                            measurements.AddSystemUnavailable("PM_METRIC_CPU_UTILIZATION");
                        }
                        else {
                            if (i == 0 || i == 9) {
                                Logger::WriteMessage(DumpRing_(r).c_str());
                            }
                            auto sample = r.Newest();
                            utilizSamples.push_back(sample);
                            measurements.AddSystem("PM_METRIC_CPU_UTILIZATION", sample.value);
                            Logger::WriteMessage(std::format("({}) {}: {}\n",
                                i, pMetricMap->at(m).narrowName, sample.value).c_str());
                        }
                    }
                }
                {
                    constexpr auto m = PM_METRIC_CPU_FREQUENCY;
                    if (!IsMetricAvailableForDevice_(intro, m, ipc::kSystemDeviceId)) {
                        measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_FREQUENCY");
                    }
                    else {
                        auto& rings = sys.telemetryData.FindRing<double>(m);
                        auto& r = rings[0];
                        if (r.Empty()) {
                            measurements.AddSystemUnavailable("PM_METRIC_CPU_FREQUENCY");
                        }
                        else {
                            if (i == 0 || i == 9) {
                                Logger::WriteMessage(DumpRing_(r).c_str());
                            }
                            auto sample = r.Newest();
                            freqSamples.push_back(sample);
                            measurements.AddSystem("PM_METRIC_CPU_FREQUENCY", sample.value);
                            Logger::WriteMessage(std::format("({}) {}: {}\n",
                                i, pMetricMap->at(m).narrowName, sample.value).c_str());
                        }
                    }
                }
            }

            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);

            // make sure samples actually change over time
            if (!utilizSamples.empty()) {
                Assert::AreNotEqual(utilizSamples.front().timestamp, utilizSamples.back().timestamp);
                Assert::AreNotEqual(utilizSamples.front().value, utilizSamples.back().value);
            }
            if (!freqSamples.empty()) {
                Assert::AreNotEqual(freqSamples.front().timestamp, freqSamples.back().timestamp);
                Assert::AreNotEqual(freqSamples.front().value, freqSamples.back().value);
            }
        }
        // full 1:1 correspondence between ring creation, ring population, and introspection availability
        TEST_METHOD(RingUtilization)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // acquire introspection with enhanced wrapper interface
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);
            auto pMetricMap = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC);

            // set telemetry period so we have a known baseline
            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 50 });

            // get the store containing adapter telemetry
            auto& sys = pComms->GetSystemDataStore();

            // allow a short warmup
            std::this_thread::sleep_for(500ms);

            // build the set of expected rings from the store, and cross-check against introspection
            Logger::WriteMessage("Store Metrics\n=============\n");
            std::map<PM_METRIC, size_t> storeRings;
            for (auto&& [met, r] : sys.telemetryData.Rings()) {
                const auto storeArraySize = sys.telemetryData.ArraySize(met);
                storeRings[met] = storeArraySize;

                // dump for review in output pane
                Logger::WriteMessage(std::format("[{}] {}\n", storeArraySize,
                    pMetricMap->at(met).narrowName).c_str());

                // validate introspection says the metric is available for the system device
                auto&& m = intro.FindMetric(met);
                bool matchedDevice = false;
                size_t introArraySize = 0;
                for (auto&& di : m.GetDeviceMetricInfo()) {
                    if (di.GetDevice().GetId() != ipc::kSystemDeviceId) {
                        // skip over non-matching devices
                        continue;
                    }
                    matchedDevice = true;
                    if (di.GetAvailability() == PM_METRIC_AVAILABILITY_AVAILABLE) {
                        introArraySize = di.GetArraySize();
                    }
                    // either way, if we get here, device matched so no need to continue
                    break;
                }
                Assert::IsTrue(matchedDevice, pMetricMap->at(met).wideName.c_str());
                Assert::AreEqual(storeArraySize, introArraySize, pMetricMap->at(met).wideName.c_str());
            }
            Logger::WriteMessage(std::format("Total: {}\n", storeRings.size()).c_str());

            // validate that the expected number of rings sets are present in the store
            Assert::AreEqual(storeRings.size(), (size_t)rn::distance(sys.telemetryData.Rings()));

            {
                // build metric use set from above store results
                std::unordered_set<svc::MetricUse> uses;
                for (auto&& [met, siz] : storeRings) {
                    if (siz > 0) {
                        uses.insert({ met, ipc::kSystemDeviceId, 0 });
                    }
                }
                // update server with metric/device usage information
                // this will trigger system telemetry collection
                client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });
            }

            // allow a short warmup
            std::this_thread::sleep_for(150ms);

            // validate that exepected rings are populated with samples and have correct dimensions
            for (auto&& [met, size] : storeRings) {
                // array sizes should match
                Assert::AreEqual(size, sys.telemetryData.ArraySize(met),
                    pMetricMap->at(met).wideName.c_str());
                std::visit([&](auto const& rings) {
                    // for each history ring in set, make sure it has at least more than one sample in it
                    for (size_t i = 0; i < size; i++) {
                        auto& name = pMetricMap->at(met).wideName;
                        Assert::IsTrue(rings[i].Size() > 1,
                            std::format(L"{}[{}]", name, i).c_str());
                        auto& sample = rings[i].Newest();
                        Logger::WriteMessage(std::format(L"{}[{}]: {}@{}\n", name, i,
                            sample.value, sample.timestamp).c_str());
                    }
                }, sys.telemetryData.FindRingVariant(met));
            }
        }
    };

    TEST_CLASS(GpuStoreTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // trying to use a store without reporting use
        TEST_METHOD(NoReport)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // acquire introspection with enhanced wrapper interface
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);
            auto pMetricMap = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC);

            // set telemetry period so we have a known baseline
            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });

            // target gpu device 1 (hardcoded for test)
            const uint32_t TargetDeviceID = 1;

            // get the store containing adapter telemetry
            auto& gpu = pComms->GetGpuDataStore(TargetDeviceID);
            for (auto&& [met, r] : gpu.telemetryData.Rings()) {
                Logger::WriteMessage(std::format(" TeleRing@{}\n", pMetricMap->at(met).narrowName).c_str());
            }
            Assert::IsTrue((size_t)rn::distance(gpu.telemetryData.Rings()) > 0);

            // allow warm-up period
            std::this_thread::sleep_for(650ms);

            if (const auto choice = pmon::tests::SelectAndLogGpuMetric(
                intro,
                TargetDeviceID,
                "InterimBroadcasterTests.GpuStoreTests.NoReport");
                choice.introspectionAvailable) {
                // we expect 0 data points in the rings for the gpu since it does not populate on init
                Assert::AreEqual(0ull, gpu.telemetryData.FindRing<double>(choice.metric).at(0).Size());
            }
        }
        // static store
        TEST_METHOD(StaticData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            // get the store containing gpu telemetry
            auto& gpu = pComms->GetGpuDataStore(1);
            machine::MeasurementSet measurements{ "InterimBroadcasterTests.GpuStoreTests.StaticData" };
            measurements.AddGpuIdentity(1, intro.FindDevice(1).GetName());
            measurements.AddGpu(1, "PM_METRIC_GPU_VENDOR", GetVendorName_(intro, gpu.statics.vendor));
            measurements.AddGpu(1, "PM_METRIC_GPU_NAME", gpu.statics.name.c_str());
            measurements.AddGpu(1, "PM_METRIC_GPU_POWER_LIMIT", gpu.statics.sustainedPowerLimit);
            measurements.AddGpu(1, "PM_METRIC_GPU_MEM_SIZE", (double)gpu.statics.memSize);
            measurements.AppendToSharedFile();

            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
        }
        TEST_METHOD(GpuStoreRejectsWrite)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            const ipc::ShmNamer namer{ client.GetShmPrefix(), client.GetShmSalt() };
            constexpr uint32_t TargetDeviceID = 1;
            (void)pComms->GetGpuDataStore(TargetDeviceID);
            AssertSegmentRejectsWrite_(namer.MakeGpuName(TargetDeviceID));
        }
        // polled store
        TEST_METHOD(PolledData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // acquire introspection with enhanced wrapper interface
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);
            auto pMetricMap = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC);

            // set telemetry period so we have a known baseline
            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 100 });

            // target gpu device 1 (hardcoded for test)
            const uint32_t TargetDeviceID = 1;

            const auto metricChoices = pmon::tests::SelectAndLogGpuMetrics(
                intro,
                TargetDeviceID,
                2,
                "InterimBroadcasterTests.GpuStoreTests.PolledData");
            std::unordered_set<svc::MetricUse> uses;
            for (const auto& choice : metricChoices) {
                if (choice.introspectionAvailable) {
                    uses.insert({ choice.metric, TargetDeviceID, 0 });
                }
            }

            // update server with metric/device usage information
            // this will trigger gpu telemetry collection
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });

            // get the store containing adapter telemetry
            auto& gpu = pComms->GetGpuDataStore(TargetDeviceID);

            // allow a short warmup
            std::this_thread::sleep_for(150ms);

            std::map<PM_METRIC, std::vector<ipc::TelemetrySample<double>>> samples;
            machine::MeasurementSet measurements{ "InterimBroadcasterTests.GpuStoreTests.PolledData" };
            measurements.AddGpuIdentity(TargetDeviceID, intro.FindDevice(TargetDeviceID).GetName());

            for (int i = 0; i < 10; i++) {
                std::this_thread::sleep_for(250ms);

                for (const auto& choice : metricChoices) {
                    if (!choice.introspectionAvailable) {
                        measurements.AddGpuIntrospectionUnavailable(TargetDeviceID, choice.symbol);
                        continue;
                    }
                    auto& rings = gpu.telemetryData.FindRing<double>(choice.metric);
                    auto& r = rings[0];
                    if (r.Empty()) {
                        measurements.AddGpuUnavailable(TargetDeviceID, choice.symbol);
                    }
                    else {
                        if (i == 0 || i == 9) {
                            Logger::WriteMessage(DumpRing_(r).c_str());
                        }

                        auto sample = r.Newest();
                        samples[choice.metric].push_back(sample);
                        measurements.AddGpu(TargetDeviceID, choice.symbol, sample.value);

                        Logger::WriteMessage(std::format("({}) {}: {}\n",
                            i, pMetricMap->at(choice.metric).narrowName, sample.value).c_str());
                    }
                }
            }

            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);

            // make sure samples actually change over time
            for (const auto& [metric, metricSamples] : samples) {
                if (!metricSamples.empty()) {
                    Assert::AreNotEqual(metricSamples.front().timestamp, metricSamples.back().timestamp,
                        pMetricMap->at(metric).wideName.c_str());
                }
            }
        }
        // full 1:1 correspondence between ring creation, ring population, and introspection availability
        TEST_METHOD(RingUtilization)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // acquire introspection with enhanced wrapper interface
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };
            pmapi::EnumMap::Refresh(intro);
            auto pMetricMap = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC);

            // set telemetry period so we have a known baseline
            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 50 });

            // target gpu device 1 (hardcoded for test)
            const uint32_t TargetDeviceID = 1;

            // get the store containing adapter telemetry
            auto& gpu = pComms->GetGpuDataStore(TargetDeviceID);

            // build the set of expected rings from introspection
            Logger::WriteMessage("Introspection Metrics\n=====================\n");
            std::map<PM_METRIC, size_t> introspectionAvailability;
            for (auto&& m : intro.GetMetrics()) {
                // only consider metrics that are polled
                if (m.GetType() != PM_METRIC_TYPE_DYNAMIC &&
                    m.GetType() != PM_METRIC_TYPE_DYNAMIC_FRAME) {
                    continue;
                }
                // check availability for target gpu
                size_t arraySize = 0;
                for (auto&& di : m.GetDeviceMetricInfo()) {
                    if (di.GetDevice().GetId() != TargetDeviceID) {
                        // skip over non-matching devices
                        continue;
                    }
                    if (di.GetAvailability() == PM_METRIC_AVAILABILITY_AVAILABLE) {
                        // if available get size (otherwise leave at 0 default)
                        arraySize = di.GetArraySize();
                    }
                    // either way, if we get here, device matched so no need to continue
                    break;
                }
                // only consider metrics associated with and available for target gpu
                if (arraySize > 0) {
                    introspectionAvailability[m.GetId()] = arraySize;
                    // dump for review in output pane
                    Logger::WriteMessage(std::format("[{}] {}\n", arraySize,
                        pMetricMap->at(m.GetId()).narrowName).c_str());
                }
            }
            Logger::WriteMessage(std::format("Total: {}\n", introspectionAvailability.size()).c_str());

            // validate that the expected number of rings sets are present in the store
            Assert::AreEqual(introspectionAvailability.size(), (size_t)rn::distance(gpu.telemetryData.Rings()));
                        
            {
                // build metric use set from above introspection results
                std::unordered_set<svc::MetricUse> uses;
                for (auto&& [met, siz] : introspectionAvailability) {
                    if (siz > 0) {
                        uses.insert({ met, TargetDeviceID, 0 });
                    }
                }
                // update server with metric/device usage information
                // this will trigger gpu telemetry collection
                client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });
            }

            // allow a short warmup
            std::this_thread::sleep_for(150ms);

            // validate that exepected rings are populated with samples and have correct dimensions
            for (auto&& [met, size] : introspectionAvailability) {
                // array sizes should match
                Assert::AreEqual(size, gpu.telemetryData.ArraySize(met),
                    pMetricMap->at(met).wideName.c_str());
                std::visit([&](auto const& rings) {
                    // for each history ring in set, make sure it has at least more than one sample in it
                    for (size_t i = 0; i < size; i++) {
                        auto& name = pMetricMap->at(met).wideName;
                        Assert::IsTrue(rings[i].Size() > 1,
                            std::format(L"{}[{}]", name, i).c_str());
                        auto& sample = rings[i].Newest();
                        Logger::WriteMessage(std::format(L"{}[{}]: {}@{}\n", name, i,
                            sample.value, sample.timestamp).c_str());
                    }
                }, gpu.telemetryData.FindRingVariant(met));
            }
        }
    };

    TEST_CLASS(NewActivationIsolationTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        TEST_METHOD(SystemOnlyLeavesGpuEmpty)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 350 });
            Logger::WriteMessage("SystemOnlyLeavesGpuEmpty: telemetry period set to 350ms\n");

            const uint32_t TargetDeviceID = 1;

            client.DispatchSync(svc::acts::ReportMetricUse::Params{ {
                { PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId, 0 },
                { PM_METRIC_CPU_FREQUENCY, ipc::kSystemDeviceId, 0 },
            } });
            Logger::WriteMessage("SystemOnlyLeavesGpuEmpty: reported CPU utilization/frequency usage\n");

            auto& sys = pComms->GetSystemDataStore();
            auto& gpu = pComms->GetGpuDataStore(TargetDeviceID);

            std::this_thread::sleep_for(machine::ScaleWait(1500ms));
            const auto logRing = [](const char* label, const ipc::SampleHistoryRing<double>& ring) {
                const auto range = ring.GetSerialRange();
                Logger::WriteMessage(std::format(
                    "{}: serial [{}, {}) count={}\n",
                    label, range.first, range.second, range.second - range.first).c_str());
                for (size_t s = range.first; s < range.second; ++s) {
                    const auto& sample = ring.At(s);
                    Logger::WriteMessage(std::format(
                        "{}[{}]: val={} ts={}\n",
                        label, s, sample.value, sample.timestamp).c_str());
                }
            };
            const auto sysAvailable = IsMetricAvailableForDevice_(intro, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId);
            const auto sysFreqAvailable = IsMetricAvailableForDevice_(intro, PM_METRIC_CPU_FREQUENCY, ipc::kSystemDeviceId);
            const auto gpuChoice = pmon::tests::SelectAndLogGpuMetric(
                intro,
                TargetDeviceID,
                "InterimBroadcasterTests.NewActivationIsolationTests.SystemOnlyLeavesGpuEmpty");
            const auto sysSize = sysAvailable ? sys.telemetryData.FindRing<double>(PM_METRIC_CPU_UTILIZATION)[0].Size() : 0ull;
            const auto sysFreqSize = sysFreqAvailable ? sys.telemetryData.FindRing<double>(PM_METRIC_CPU_FREQUENCY)[0].Size() : 0ull;
            const auto gpuSize = gpuChoice.introspectionAvailable ? gpu.telemetryData.FindRing<double>(gpuChoice.metric)[0].Size() : 0ull;
            Logger::WriteMessage(std::format(
                "SystemOnlyLeavesGpuEmpty: sizes cpu_util={} cpu_freq={} {}={}\n",
                sysSize, sysFreqSize, gpuChoice.symbol, gpuSize).c_str());
            machine::MeasurementSet measurements{ "InterimBroadcasterTests.NewActivationIsolationTests.SystemOnlyLeavesGpuEmpty" };
            measurements.AddGpuIdentity(TargetDeviceID, intro.FindDevice(TargetDeviceID).GetName());
            if (!sysAvailable) {
                measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_UTILIZATION");
            }
            else if (sysSize == 0) {
                measurements.AddSystemUnavailable("PM_METRIC_CPU_UTILIZATION");
            }
            else {
                auto& sysRings = sys.telemetryData.FindRing<double>(PM_METRIC_CPU_UTILIZATION);
                logRing("cpu_util", sysRings[0]);
                const auto range = sysRings[0].GetSerialRange();
                measurements.AddSystem("PM_METRIC_CPU_UTILIZATION", sysRings[0].At(range.second - 1).value);
            }
            if (!sysFreqAvailable) {
                measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_FREQUENCY");
            }
            else if (sysFreqSize == 0) {
                measurements.AddSystemUnavailable("PM_METRIC_CPU_FREQUENCY");
            }
            else {
                auto& sysFreqRings = sys.telemetryData.FindRing<double>(PM_METRIC_CPU_FREQUENCY);
                logRing("cpu_freq", sysFreqRings[0]);
                const auto range = sysFreqRings[0].GetSerialRange();
                measurements.AddSystem("PM_METRIC_CPU_FREQUENCY", sysFreqRings[0].At(range.second - 1).value);
            }
            if (!gpuChoice.introspectionAvailable) {
                measurements.AddGpuIntrospectionUnavailable(TargetDeviceID, gpuChoice.symbol);
            }
            else if (gpuSize != 0) {
                auto& gpuRings = gpu.telemetryData.FindRing<double>(gpuChoice.metric);
                logRing(gpuChoice.symbol, gpuRings[0]);
            }
            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
            Assert::AreEqual(0ull, gpuSize,
                std::format(L"Expected selected GPU metric ring size == 0, got {}", gpuSize).c_str());
        }
        TEST_METHOD(GpuOnlyLeavesSystemEmpty)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            auto pIntro = pComms->GetIntrospectionRoot();
            pmapi::intro::Root intro{ pIntro, [](auto* p) { delete p; } };

            client.DispatchSync(svc::acts::SetTelemetryPeriod::Params{ .telemetrySamplePeriodMs = 350 });
            Logger::WriteMessage("GpuOnlyLeavesSystemEmpty: telemetry period set to 350ms\n");

            const uint32_t TargetDeviceID = 1;

            const auto gpuMetricChoices = pmon::tests::SelectAndLogGpuMetrics(
                intro,
                TargetDeviceID,
                2,
                "InterimBroadcasterTests.NewActivationIsolationTests.GpuOnlyLeavesSystemEmpty");
            std::unordered_set<svc::MetricUse> uses;
            for (const auto& choice : gpuMetricChoices) {
                if (choice.introspectionAvailable) {
                    uses.insert({ choice.metric, TargetDeviceID, 0 });
                }
            }
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ std::move(uses) });
            Logger::WriteMessage("GpuOnlyLeavesSystemEmpty: reported selected GPU metric usage\n");

            auto& sys = pComms->GetSystemDataStore();
            auto& gpu = pComms->GetGpuDataStore(TargetDeviceID);

            std::this_thread::sleep_for(machine::ScaleWait(1500ms));
            const auto logRing = [](const char* label, const ipc::SampleHistoryRing<double>& ring) {
                const auto range = ring.GetSerialRange();
                Logger::WriteMessage(std::format(
                    "{}: serial [{}, {}) count={}\n",
                    label, range.first, range.second, range.second - range.first).c_str());
                for (size_t s = range.first; s < range.second; ++s) {
                    const auto& sample = ring.At(s);
                    Logger::WriteMessage(std::format(
                        "{}[{}]: val={} ts={}\n",
                        label, s, sample.value, sample.timestamp).c_str());
                }
            };
            const auto sysAvailable = IsMetricAvailableForDevice_(intro, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId);
            std::map<PM_METRIC, size_t> gpuSizes;
            for (const auto& choice : gpuMetricChoices) {
                gpuSizes[choice.metric] = choice.introspectionAvailable ?
                    gpu.telemetryData.FindRing<double>(choice.metric)[0].Size() : 0ull;
            }
            const auto sysSize = sysAvailable ? sys.telemetryData.FindRing<double>(PM_METRIC_CPU_UTILIZATION)[0].Size() : 0ull;
            for (const auto& choice : gpuMetricChoices) {
                Logger::WriteMessage(std::format(
                    "GpuOnlyLeavesSystemEmpty: size {}={}\n",
                    choice.symbol, gpuSizes[choice.metric]).c_str());
            }
            Logger::WriteMessage(std::format(
                "GpuOnlyLeavesSystemEmpty: size cpu_util={}\n", sysSize).c_str());
            machine::MeasurementSet measurements{ "InterimBroadcasterTests.NewActivationIsolationTests.GpuOnlyLeavesSystemEmpty" };
            measurements.AddGpuIdentity(TargetDeviceID, intro.FindDevice(TargetDeviceID).GetName());
            for (const auto& choice : gpuMetricChoices) {
                const auto gpuSize = gpuSizes[choice.metric];
                if (!choice.introspectionAvailable) {
                    measurements.AddGpuIntrospectionUnavailable(TargetDeviceID, choice.symbol);
                }
                else if (gpuSize == 0) {
                    measurements.AddGpuUnavailable(TargetDeviceID, choice.symbol);
                }
                else {
                    auto& gpuRings = gpu.telemetryData.FindRing<double>(choice.metric);
                    logRing(choice.symbol, gpuRings[0]);
                    const auto range = gpuRings[0].GetSerialRange();
                    measurements.AddGpu(TargetDeviceID, choice.symbol, gpuRings[0].At(range.second - 1).value);
                }
            }
            if (!sysAvailable) {
                measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_UTILIZATION");
            }
            else if (sysSize != 0) {
                auto& sysRings = sys.telemetryData.FindRing<double>(PM_METRIC_CPU_UTILIZATION);
                logRing("cpu_util", sysRings[0]);
            }
            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
            Assert::AreEqual(0ull, sysSize,
                std::format(L"Expected cpu utilization ring size == 0, got {}", sysSize).c_str());
        }
    };

    TEST_CLASS(FrameStoreRealtimeTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // static store
        TEST_METHOD(StaticData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // launch target and track it
            auto pres = fixture_.LaunchPresenter();
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            // open the store
            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);

            // verify static data
            auto& store = pComms->GetFrameDataStore(pres.GetId());
            Assert::AreEqual(pres.GetId(), store.bookkeeping.processId);
            const std::string staticAppName = store.statics.applicationName.c_str();
            Assert::AreEqual("PresentBench2.exe"s, staticAppName);
        }
        TEST_METHOD(FrameStoreRejectsWrite)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            auto pres = fixture_.LaunchPresenter();
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });
            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);

            AssertSegmentRejectsWrite_(trackRes.frameSegmentName);
        }
        TEST_METHOD(TrackUntrack)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // launch target and track it
            auto pres = fixture_.LaunchPresenter();
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            // verify the store exists
            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);

            // verify the service tracking, as expected
            {
                const auto sta = fixture_.service->QueryStatus();
                Assert::AreEqual(1ull, sta.trackedPids.size());
                Assert::IsTrue(sta.trackedPids.contains(pres.GetId()));
                Assert::AreEqual(1ull, sta.frameStorePids.size());
                Assert::IsTrue(sta.frameStorePids.contains(pres.GetId()));
            }

            // stop tracking
            client.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });

            // close the segment
            pComms->CloseFrameDataStore(pres.GetId());

            // verify the service not tracking, as expected
            {
                const auto sta = fixture_.service->QueryStatus();
                Assert::AreEqual(0ull, sta.trackedPids.size());
                Assert::AreEqual(0ull, sta.frameStorePids.size());
            }

            // verify segment can no longer be opened
            Assert::ExpectException<std::exception>([&] {
                pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
            });
        }
        TEST_METHOD(RetainedReadHandleDoesNotBlockRetrack)
        {
            mid::ActionClient ownerClient{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(ownerClient.GetShmPrefix(), ownerClient.GetShmSalt());
            auto pres = fixture_.LaunchPresenter();
            ownerClient.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            std::this_thread::sleep_for(1ms);
            const auto firstTrack = ownerClient.DispatchSync(
                svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            const std::wstring wideName{ firstTrack.frameSegmentName.begin(), firstTrack.frameSegmentName.end() };
            util::win::Handle pin{ OpenFileMappingW(FILE_MAP_READ, FALSE, wideName.c_str()) };
            Assert::IsTrue((bool)pin);

            // Keep the first generation mapped across stop/retrack without accessing its
            // managed objects after the service destroys them.
            ipc::ViewedDataSegment<ipc::FrameDataStore> oldView{ firstTrack.frameSegmentName };
            pmon::tests::WaitForFirstFrame(oldView.GetStore().frameData, "retained-handle-first-gen");

            ownerClient.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });

            mid::ActionClient retryClient{ fixture_.GetCommonArgs().ctrlPipe };
            const auto secondTrack = retryClient.DispatchSync(
                svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            Assert::AreNotEqual(firstTrack.frameSegmentName, secondTrack.frameSegmentName);

            pComms->OpenFrameDataStore(pres.GetId(), secondTrack.frameSegmentName);
            auto& newFrames = pComms->GetFrameDataStore(pres.GetId()).frameData;
            const auto newRange1 = pmon::tests::WaitForFirstFrame(
                newFrames, "retained-handle-second-gen");
            // Poll for further progress rather than assuming a second batch arrives
            // within a fixed 100ms window under full-suite load.
            const auto progressDeadline = std::chrono::steady_clock::now() +
                machine::ScaleWait(pmon::tests::DefaultFirstFrameWaitLimit);
            auto newRange2 = newFrames.GetSerialRange();
            while (newRange2.second <= newRange1.second &&
                std::chrono::steady_clock::now() < progressDeadline) {
                std::this_thread::sleep_for(25ms);
                newRange2 = newFrames.GetSerialRange();
            }

            Assert::IsTrue(newRange2.second > newRange1.second,
                L"Expected new generation segment to continue receiving frames");

            retryClient.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });
        }
        TEST_METHOD(FrameSegmentNameCollisionRetries)
        {
            // Exercise CreateOrGet in-process so the generation override is visible
            // to the same process that allocates the segment (not the service child).
            constexpr const char* kPrefix = "pm_frame_gen_collision_test";
            constexpr uint32_t kPid = 424242;
            constexpr const char* kCollideGen = "0123456789abcdef";
            constexpr const char* kOkGen = "fedcba9876543210";

            auto pComms = ipc::MakeServiceComms(kPrefix, 64, 64);
            const auto& namer = pComms->GetNamer();
            const auto collideName = namer.MakeFrameName(kPid, kCollideGen);
            const auto expectedName = namer.MakeFrameName(kPid, kOkGen);

            util::win::Handle collidePin{ CreateFileMappingA(
                INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, collideName.c_str()) };
            Assert::IsTrue((bool)collidePin);

            std::atomic<int> generationCalls{ 0 };
            ipc::ShmNamer::SetFrameGenerationOverride([&] {
                if (generationCalls.fetch_add(1) == 0) {
                    return std::string{ kCollideGen };
                }
                return std::string{ kOkGen };
            });
            struct ClearOverride
            {
                ~ClearOverride() { ipc::ShmNamer::ClearFrameGenerationOverride(); }
            } clearOverride;

            const auto ref = pComms->CreateOrGetFrameDataSegment(kPid, false);
            Assert::AreEqual(expectedName, ref.segmentName);
            Assert::IsTrue((bool)ref.segment);
            Assert::IsTrue(generationCalls.load() >= 2);
            Assert::AreEqual(expectedName, *pComms->GetFrameSegmentName(kPid));
        }
        TEST_METHOD(SharedSessionKeepsSameSegmentName)
        {
            mid::ActionClient firstClient{ fixture_.GetCommonArgs().ctrlPipe };
            auto pres = fixture_.LaunchPresenter();
            const auto firstTrack = firstClient.DispatchSync(
                svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            mid::ActionClient secondClient{ fixture_.GetCommonArgs().ctrlPipe };
            const auto secondTrack = secondClient.DispatchSync(
                svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            Assert::AreEqual(firstTrack.frameSegmentName, secondTrack.frameSegmentName);

            secondClient.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });
            firstClient.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });
        }
        // make sure we get frames over time
        TEST_METHOD(ReadFrames)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // launch target and track it
            auto pres = fixture_.LaunchPresenter();
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            // make sure the flush period propagates to the flusher thread
            std::this_thread::sleep_for(1ms);
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            // open the store
            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
            auto& frames = pComms->GetFrameDataStore(pres.GetId()).frameData;

            pmon::tests::WaitForFirstFrame(frames, "realtime-read");

            // verify that frames are added over time
            const auto range1 = frames.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range1.first, range1.second).c_str());
            // TODO: We expect 100ms waits to be sufficient at the presenter frame rate.
            // On some systems the second interval requires substantially more time.
            // Investigate the source of this delay and restore both waits to 100ms.
            std::this_thread::sleep_for(machine::ScaleWait(1500ms));
            const auto range2 = frames.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range2.first, range2.second).c_str());
            std::this_thread::sleep_for(machine::ScaleWait(2500ms));
            const auto range3 = frames.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range3.first, range3.second).c_str());

            Assert::IsTrue(range1.second - range1.first < range2.second - range2.first);
            Assert::IsTrue(range2.second - range2.first < range3.second - range3.first);
        }
    };

    static util::win::Handle FindServiceThread_(uint32_t servicePid, std::wstring_view name)
    {
        auto hThread = pmon::tests::FindThreadByName(servicePid, name);
        Assert::IsTrue((bool)hThread, std::format(L"Could not find {} thread in service", name).c_str());
        return hThread;
    }

    static uint64_t SampleThreadCycles_(const util::win::Handle& hThread)
    {
        Assert::IsTrue(pmon::tests::IsThreadRunning(hThread), L"Service thread exited unexpectedly");
        return pmon::tests::GetThreadCycles(hThread);
    }

    static void AssertThreadDormant_(const util::win::Handle& hThread,
        std::chrono::milliseconds duration, const wchar_t* message)
    {
        constexpr uint64_t schedulingNoiseToleranceCycles = 100'000;
        const auto before = SampleThreadCycles_(hThread);
        std::this_thread::sleep_for(duration);
        const auto after = SampleThreadCycles_(hThread);
        Assert::IsTrue(after >= before, L"Thread cycle count moved backwards");
        Assert::IsTrue(after - before <= schedulingNoiseToleranceCycles,
            std::format(L"{} (cycle delta: {})", message, after - before).c_str());
    }

    TEST_CLASS(IdleThreadTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // with a client connected but nothing tracked, the output thread should never wake
        TEST_METHOD(OutputThreadNoWakeWhileIdle)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            const auto hThread = FindServiceThread_(fixture_.service->GetId(), L"frame-out");
            AssertThreadDormant_(hThread, 1s, L"Output thread ran while idle");
        }
        // with a client connected but nothing tracked, the main thread should never wake
        TEST_METHOD(MainThreadNoWakeWhileIdle)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            const auto hThread = FindServiceThread_(fixture_.service->GetId(), L"pm-main");
            AssertThreadDormant_(hThread, 1s, L"Main thread ran while idle");
        }
        // periodic log flushing follows the same rule as the idle check: telemetry metric use
        // keeps the flusher waking, but frame-only and static-only use must not
        TEST_METHOD(LogFlusherNoWakeWithoutTelemetryUse)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            const auto hFlusher = FindServiceThread_(fixture_.service->GetId(), L"log-flush");

            // telemetry use: the flusher wakes periodically (proves the measurement can see it)
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ {
                { PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId, 0 },
            } });
            const auto activeStart = SampleThreadCycles_(hFlusher);
            std::this_thread::sleep_for(machine::ScaleWait(1500ms));
            Assert::IsTrue(SampleThreadCycles_(hFlusher) > activeStart,
                L"Log flusher did not run while telemetry metrics were in use");

            // frame-only and static-only use: the flusher must stop waking
            client.DispatchSync(svc::acts::ReportMetricUse::Params{ {
                { PM_METRIC_CPU_BUSY, ipc::kUniversalDeviceId, 0 },
                { PM_METRIC_GPU_NAME, 1, 0 },
            } });
            // let a flush already in flight finish before measuring
            std::this_thread::sleep_for(machine::ScaleWait(1s));
            AssertThreadDormant_(hFlusher, 2s, L"Log flusher ran with only frame and static metrics in use");
        }
        // a tracked target that exits without an untrack call leaves a stale pid in the client's
        // tracking record; periodic log flushing must follow the live targets, not that record
        TEST_METHOD(LogFlusherNoWakeAfterTargetExit)
        {
            // target exit reaches the service through the kernel process ETW provider, which a
            // non-elevated service cannot enable; without it the exit is never observed
            if (!util::win::WeAreElevated()) {
                Logger::WriteMessage("Skipping: service is not elevated, so process exit events are unavailable\n");
                return;
            }
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());
            const auto hFlusher = FindServiceThread_(fixture_.service->GetId(), L"log-flush");

            auto pres = fixture_.LaunchPresenter();
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });
            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
            pmon::tests::WaitForFirstFrame(pComms->GetFrameDataStore(pres.GetId()).frameData,
                "log-flusher-target-exit");

            // live tracked target: the flusher wakes periodically (proves the measurement can see it)
            const auto activeStart = SampleThreadCycles_(hFlusher);
            std::this_thread::sleep_for(machine::ScaleWait(1500ms));
            Assert::IsTrue(SampleThreadCycles_(hFlusher) > activeStart,
                L"Log flusher did not run while a tracked target was live");

            // the target exits; the client keeps its session and never untracks
            pres.Murder();

            // the etw-flush loop notices the exit within one flush period and disables the flusher
            std::this_thread::sleep_for(machine::ScaleWait(1s));
            AssertThreadDormant_(hFlusher, 2s, L"Log flusher kept waking after the tracked target exited");
        }
        // output thread should wake to process frames while tracking, then go dormant after untracking
        // main thread is not involved in realtime tracking and should stay dormant throughout
        TEST_METHOD(DormantAfterUntrack)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            const auto hMain = FindServiceThread_(fixture_.service->GetId(), L"pm-main");
            const auto mainStart = SampleThreadCycles_(hMain);

            auto pres = fixture_.LaunchPresenter();
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            std::this_thread::sleep_for(1ms);
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
            pmon::tests::WaitForFirstFrame(pComms->GetFrameDataStore(pres.GetId()).frameData,
                "output-thread-dormant");

            // verify the output thread is actively running to process frames while tracking
            const auto hOutput = FindServiceThread_(fixture_.service->GetId(), L"frame-out");
            const auto trackingStart = SampleThreadCycles_(hOutput);
            std::this_thread::sleep_for(machine::ScaleWait(200ms));
            const auto trackingEnd = SampleThreadCycles_(hOutput);
            Assert::IsTrue(trackingEnd > trackingStart, L"Output thread did not run while tracking");

            client.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });
            pComms->CloseFrameDataStore(pres.GetId());

            // allow any in-flight event batches to drain before measuring the dormant period
            std::this_thread::sleep_for(machine::ScaleWait(500ms));
            AssertThreadDormant_(hOutput, 1s, L"Output thread ran after tracking stopped");

            const auto mainEnd = SampleThreadCycles_(hMain);
            constexpr uint64_t schedulingNoiseToleranceCycles = 100'000;
            Assert::IsTrue(mainEnd >= mainStart, L"Main thread cycle count moved backwards");
            Assert::IsTrue(mainEnd - mainStart <= schedulingNoiseToleranceCycles,
                std::format(L"Main thread ran during track/untrack cycle (cycle delta: {})",
                    mainEnd - mainStart).c_str());
        }
    };

    static size_t GetProcessWorkingSet_(uint32_t pid)
    {
        util::win::Handle hProc{ OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) };
        Assert::IsTrue((bool)hProc, L"Could not open service process");
        PROCESS_MEMORY_COUNTERS counters{ .cb = sizeof(counters) };
        Assert::IsTrue((bool)GetProcessMemoryInfo(hProc, &counters, sizeof(counters)),
            L"Could not query service memory counters");
        return counters.WorkingSetSize;
    }

    // track a presenter long enough for frames to flow, then untrack it; returns the
    // service working set sampled immediately after tracking stops
    static size_t TrackThenUntrack_(TestFixture& fixture, mid::ActionClient& client,
        ipc::MiddlewareComms& comms)
    {
        auto pres = fixture.LaunchPresenter();
        client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
        const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });
        comms.OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
        pmon::tests::WaitForFirstFrame(comms.GetFrameDataStore(pres.GetId()).frameData, "idle-trim");
        std::this_thread::sleep_for(machine::ScaleWait(500ms));
        client.DispatchSync(svc::acts::StopTracking::Params{ .targetPid = pres.GetId() });
        comms.CloseFrameDataStore(pres.GetId());
        return GetProcessWorkingSet_(fixture.service->GetId());
    }

    TEST_CLASS(IdleTrimTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup();
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // after tracking stops the service should trim its working set once the idle
        // timeout elapses, and the main thread should not keep waking afterwards
        TEST_METHOD(TrimsWorkingSetAfterUntrack)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            const auto svcPid = fixture_.service->GetId();
            const auto activeWs = TrackThenUntrack_(fixture_, client, *pComms);
            // any startup trim has either already run or was skipped while tracking, so the
            // next counted trim is the one caused by going idle
            const auto trimsBefore = fixture_.service->QueryStatus().idleTrims;

            // the service is not idle until the telemetry stack loaded by the first client
            // session is released (10s after its last use), and the trim fires 10s (+ up to
            // 2s coalescing tolerance) after that. Wait for the service to report the trim:
            // the working set also shrinks when the stack unloads or when Windows trims it.
            const auto deadline = std::chrono::steady_clock::now() + machine::ScaleWait(35s);
            uint32_t trimsAfter = trimsBefore;
            while (std::chrono::steady_clock::now() < deadline) {
                trimsAfter = fixture_.service->QueryStatus().idleTrims;
                if (trimsAfter > trimsBefore) {
                    break;
                }
                std::this_thread::sleep_for(200ms);
            }
            Assert::IsTrue(trimsAfter > trimsBefore, L"Service did not trim its working set after going idle");

            const auto idleWs = GetProcessWorkingSet_(svcPid);
            Logger::WriteMessage(std::format("working set active={} idle={}\n", activeWs, idleWs).c_str());
            Assert::IsTrue(idleWs <= activeWs / 2,
                std::format(L"Working set was not reduced by the idle trim (active={} idle={})",
                    activeWs, idleWs).c_str());

            // the trim is a one-shot timer, not a poll: main thread must go back to sleep
            // and no further trims may run while nothing changes
            const auto hMain = FindServiceThread_(svcPid, L"pm-main");
            AssertThreadDormant_(hMain, 2s, L"Main thread kept waking after idle trim");
            Assert::AreEqual(trimsAfter, fixture_.service->QueryStatus().idleTrims,
                L"Idle trim repeated while the service stayed idle");
        }
    };

    TEST_CLASS(PlaybackStopTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--etl-test-file"s, R"(..\..\Tests\AuxData\Data\P00HeaWin2080.etl)",
                "--pace-playback"s,
            });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // stop playback request must wake the main thread so that it tears down the playback session
        TEST_METHOD(StopPlaybackEndsSession)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            const uint32_t pid = 12820;
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pid, .isPlayback = true });
            pComms->OpenFrameDataStore(pid, trackRes.frameSegmentName);
            pmon::tests::WaitForFirstFrame(pComms->GetFrameDataStore(pid).frameData, "playback-stop");

            const auto servicePid = fixture_.service->GetId();
            Assert::IsTrue((bool)pmon::tests::FindThreadByName(servicePid, L"frame-out"),
                L"Expected playback output thread while playing back");
            std::this_thread::sleep_for(machine::ScaleWait(100ms));

            client.DispatchSync(svc::acts::StopPlayback::Params{});

            // session teardown joins the playback output thread
            const auto deadline = std::chrono::steady_clock::now() + machine::ScaleWait(10s);
            bool outputThreadGone = false;
            while (std::chrono::steady_clock::now() < deadline) {
                if (!pmon::tests::FindThreadByName(servicePid, L"frame-out")) {
                    outputThreadGone = true;
                    break;
                }
                std::this_thread::sleep_for(20ms);
            }
            Assert::IsTrue(outputThreadGone, L"Playback session was not stopped after StopPlayback");
        }
    };

    TEST_CLASS(FrameStoreRealtimeWrapTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--frame-ring-samples"s, "64"s,
            });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        TEST_METHOD(WrapNoMissingFrames)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pres = fixture_.LaunchPresenter();
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            std::this_thread::sleep_for(1ms);
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
            auto& ring = pComms->GetFrameDataStore(pres.GetId()).frameData;

            pmon::tests::WaitForFirstFrame(ring, "rt-wrap-no-miss");

            size_t lastProcessed = 0;
            bool missed = false;
            bool sawWrap = false;
            bool hasPreviousFrame = false;
            ipc::FrameData previousFrame{};
            uint64_t previousStamp = 0;
            size_t previousSerial = 0;
            util::PrecisionWaiter waiter;

            for (size_t i = 0; i < 229; ++i) {
                waiter.Wait(0.008);
                const auto range = ring.GetSerialRange();
                Logger::WriteMessage(std::format(
                    "rt-wrap-no-miss: range [{}, {}), lastProcessed={}\n",
                    range.first, range.second, lastProcessed).c_str());
                if (range.first > 0) {
                    sawWrap = true;
                }
                if (range.first > lastProcessed) {
                    missed = true;
                }
                const size_t start = (std::max)(lastProcessed, range.first);
                for (size_t s = start; s < range.second; ++s) {
                    const auto frame = ring.At(s);
                    const uint64_t stamp = frame.presentStartTime + frame.timeInPresent;
                    if (hasPreviousFrame) {
                        const bool frameIdInOrder = frame.frameId >= previousFrame.frameId;
                        const bool timestampInOrder = stamp >= previousStamp;
                        const auto assertMessage = std::format(
                            "Frame order assert failed: expected current frameId >= previous frameId and current stamp >= previous stamp.\n"
                            "Checks: frameId {} >= {} is {}; stamp {} >= {} is {}.\n"
                            "Previous: serial={} frameId={} appFrameId={} pid={} tid={} swapChain=0x{:X} presentStartTime={} timeInPresent={} stamp={}\n"
                            "Current:  serial={} frameId={} appFrameId={} pid={} tid={} swapChain=0x{:X} presentStartTime={} timeInPresent={} stamp={}",
                            frame.frameId, previousFrame.frameId, frameIdInOrder,
                            stamp, previousStamp, timestampInOrder,
                            previousSerial, previousFrame.frameId, previousFrame.appFrameId,
                            previousFrame.processId, previousFrame.threadId, previousFrame.swapChainAddress,
                            previousFrame.presentStartTime, previousFrame.timeInPresent, previousStamp,
                            s, frame.frameId, frame.appFrameId, frame.processId, frame.threadId,
                            frame.swapChainAddress, frame.presentStartTime, frame.timeInPresent, stamp);
                        const std::wstring wideAssertMessage{ assertMessage.begin(), assertMessage.end() };
                        Assert::IsTrue(frameIdInOrder && timestampInOrder, wideAssertMessage.c_str());
                    }
                    previousFrame = frame;
                    previousStamp = stamp;
                    previousSerial = s;
                    hasPreviousFrame = true;
                }
                lastProcessed = range.second;
            }

            Assert::IsTrue(sawWrap, L"Expected ring to wrap");
            Assert::IsFalse(missed, L"Expected no missing frames with frequent reads");
            Assert::IsTrue(lastProcessed > 0);
        }
        TEST_METHOD(WrapMissingFrames)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            auto pres = fixture_.LaunchPresenter();
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            std::this_thread::sleep_for(1ms);
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pres.GetId() });

            pComms->OpenFrameDataStore(pres.GetId(), trackRes.frameSegmentName);
            auto& ring = pComms->GetFrameDataStore(pres.GetId()).frameData;

            pmon::tests::WaitForFirstFrame(ring, "rt-wrap-miss");

            auto range = ring.GetSerialRange();
            for (size_t i = 0; i < 40 && range.first == 0; ++i) {
                std::this_thread::sleep_for(100ms);
                range = ring.GetSerialRange();
            }
            Logger::WriteMessage(std::format(
                "rt-wrap-miss: range [{}, {})\n", range.first, range.second).c_str());

            Assert::IsTrue(range.first > 0, L"Expected missing frames after delay");
            Assert::IsTrue(range.second > range.first);
        }
    };

    TEST_CLASS(FrameStorePacedPlaybackTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--etl-test-file"s, R"(..\..\Tests\AuxData\Data\P00HeaWin2080.etl)",
                "--pace-playback"s,
            });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // static store
        TEST_METHOD(StaticData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // track known target
            const uint32_t pid = 12820;
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pid, .isPlayback = true });

            // open the store
            pComms->OpenFrameDataStore(pid, trackRes.frameSegmentName);

            // verify static data
            auto& store = pComms->GetFrameDataStore(pid);
            pmon::tests::WaitForFirstFrame(store.frameData, "paced-playback-static");
            Assert::AreEqual(pid, store.bookkeeping.processId);
            const std::string staticAppName = store.statics.applicationName.c_str();
            Assert::AreEqual("Heaven.exe"s, staticAppName);
        }
        // make sure we get frames over time
        TEST_METHOD(ReadFrames)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // set up a fast flush
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            // make sure the flush period propagates to the flusher thread
            std::this_thread::sleep_for(1ms);
            // we know the pid of interest in this etl file, track it
            const uint32_t pid = 12820;
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pid, .isPlayback = true });

            // open the store
            pComms->OpenFrameDataStore(pid, trackRes.frameSegmentName);
            auto& frames = pComms->GetFrameDataStore(pid).frameData;

            pmon::tests::WaitForFirstFrame(frames, "paced-playback-read");

            // verify that frames are added over time
            const auto range1 = frames.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range1.first, range1.second).c_str());
            std::this_thread::sleep_for(machine::ScaleWait(100ms));
            const auto range2 = frames.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range2.first, range2.second).c_str());
            std::this_thread::sleep_for(machine::ScaleWait(100ms));
            const auto range3 = frames.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range3.first, range3.second).c_str());

            Assert::IsTrue(range1.second - range1.first < range2.second - range2.first);
            Assert::IsTrue(range2.second - range2.first < range3.second - range3.first);
        }
    };
    
    TEST_CLASS(FrameStoreBackpressuredPlaybackTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--etl-test-file"s, R"(..\..\Tests\AuxData\Data\P00HeaWin2080.etl)"s
            });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // static store
        TEST_METHOD(StaticData)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // track known target
            const uint32_t pid = 12820;
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{ .targetPid = pid, .isPlayback = true });

            // open the store
            pComms->OpenFrameDataStore(pid, trackRes.frameSegmentName);

            // verify static data
            auto& store = pComms->GetFrameDataStore(pid);
            pmon::tests::WaitForFirstFrame(store.frameData, "backpressured-playback-static");
            Assert::AreEqual(pid, store.bookkeeping.processId);
            const std::string staticAppName = store.statics.applicationName.c_str();
            Assert::AreEqual("Heaven.exe"s, staticAppName);
        }
        // make sure we get frames over time
        TEST_METHOD(ReadFrames)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            // set up a fast flush
            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            // make sure the flush period propagates to the flusher thread
            std::this_thread::sleep_for(1ms);

            // we know the pid of interest in this etl file, track it
            const uint32_t pid = 12820;
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{
                .targetPid = pid, .isPlayback = true, .isBackpressured = true });

            // open the store
            pComms->OpenFrameDataStore(pid, trackRes.frameSegmentName);
            auto& ring = pComms->GetFrameDataStore(pid).frameData;

            pmon::tests::WaitForFirstFrame(ring, "backpressured-playback");

            struct Row { uint64_t timestamp; uint64_t timeInPresent; };
            std::vector<Row> frames;
            uint64_t lastProcessed = 0;

            const auto appendRange = [&](std::pair<uint64_t, uint64_t> range) {
                for (uint64_t s = (std::max)(lastProcessed, range.first); s < range.second; ++s) {
                    auto& p = ring.At(s);
                    frames.push_back(Row{
                        .timestamp = p.presentStartTime + p.timeInPresent,
                        .timeInPresent = p.timeInPresent,
                        });
                }
                lastProcessed = range.second;
            };

            const auto range1 = ring.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range1.first, range1.second).c_str());
            appendRange(range1);
            client.DispatchDetached(svc::acts::ReportFrameReadProgress::Params{
                .targetPid = pid,
                .nextReadSerial = range1.second,
            });

            std::this_thread::sleep_for(machine::ScaleWait(300ms));

            const auto range2 = ring.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range2.first, range2.second).c_str());
            appendRange(range2);
            client.DispatchDetached(svc::acts::ReportFrameReadProgress::Params{
                .targetPid = pid,
                .nextReadSerial = range2.second,
            });

            std::this_thread::sleep_for(machine::ScaleWait(500ms));

            const auto range3 = ring.GetSerialRange();
            Logger::WriteMessage(std::format("range [{},{})\n", range3.first, range3.second).c_str());
            appendRange(range3);
            client.DispatchDetached(svc::acts::ReportFrameReadProgress::Params{
                .targetPid = pid,
                .nextReadSerial = range3.second,
            });

            // output timestamp of each frame
            const auto outpath = fs::path{ outFolder_ } /
                std::format("broadcaster-frames-{:%Y%m%d-%H%M%S}.csv", std::chrono::system_clock::now());
            Logger::WriteMessage(std::format("Writing output to: {}\n",
                fs::absolute(outpath).string()).c_str());

            std::ofstream frameFile{ outpath };
            frameFile << "timestamp,timeInPresent\n";
            for (const auto& r : frames) {
                frameFile << r.timestamp << ',' << r.timeInPresent << "\n";
            }

            Assert::AreEqual(0ull, range1.first);
            Assert::IsTrue(range2.first <= range1.second);
            Assert::IsTrue(range3.first <= range2.second);
            // known issue with PresentData is that it sometimes outputs 24 rogue frames at
            // the end for P00; we can ignore these for the time being, issue added to board
            Assert::IsTrue(range3.second == 1905ull || range3.second == 1929ull);
        }
    };

    TEST_CLASS(FrameStorePlaybackBackpressureWrapTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--etl-test-file"s, R"(..\..\Tests\AuxData\Data\P01TimeSpyDemoFS2080.etl)"s,
                "--frame-ring-samples"s, "32"s,
            });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        TEST_METHOD(BackpressurePreventsMissingFrames)
        {
            mid::ActionClient client{ fixture_.GetCommonArgs().ctrlPipe };
            auto pComms = ipc::MakeMiddlewareComms(client.GetShmPrefix(), client.GetShmSalt());

            client.DispatchSync(svc::acts::SetEtwFlushPeriod::Params{ .etwFlushPeriodMs = 8 });
            std::this_thread::sleep_for(1ms);

            const uint32_t pid = 19736;
            const auto trackRes = client.DispatchSync(svc::acts::StartTracking::Params{
                .targetPid = pid, .isPlayback = true, .isBackpressured = true });

            pComms->OpenFrameDataStore(pid, trackRes.frameSegmentName);
            auto& ring = pComms->GetFrameDataStore(pid).frameData;

            pmon::tests::WaitForFirstFrame(ring, "pb-wrap-backpressure");

            size_t lastProcessed = 0;
            bool missed = false;
            bool sawWrap = false;

            for (size_t i = 0; i < 10; ++i) {
                std::this_thread::sleep_for(machine::ScaleWait(300ms));
                const auto range = ring.GetSerialRange();
                Logger::WriteMessage(std::format(
                    "pb-wrap-backpressure: range [{}, {}), lastProcessed={}\n",
                    range.first, range.second, lastProcessed).c_str());
                if (range.first > 0) {
                    sawWrap = true;
                }
                if (range.first > lastProcessed) {
                    missed = true;
                }
                const size_t start = (std::max)(lastProcessed, range.first);
                for (size_t s = start; s < range.second; ++s) {
                    (void)ring.At(s);
                }
                client.DispatchDetached(svc::acts::ReportFrameReadProgress::Params{
                    .targetPid = pid,
                    .nextReadSerial = range.second,
                });
                lastProcessed = range.second;
            }

            Assert::IsTrue(sawWrap, L"Expected ring to wrap during playback");
            Assert::IsFalse(missed, L"Expected backpressure to prevent missing frames");
            Assert::IsTrue(lastProcessed > 0);
        }
    };

    TEST_CLASS(FrameStoreBackpressuredPlayback3DMTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--etl-test-file"s, R"(..\..\Tests\AuxData\Data\P01TimeSpyDemoFS2080.etl)"s
                });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        TEST_METHOD(ReadFrames)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };

            // set up a fast flush
            session.SetEtwFlushPeriod(8);
            // make sure the flush period propagates to the flusher thread
            std::this_thread::sleep_for(1ms);

            // setup query
            PM_BEGIN_FIXED_FRAME_QUERY(FQ)
                pmapi::FixedQueryElement timestamp{ this, PM_METRIC_CPU_START_QPC };
                pmapi::FixedQueryElement timeInPres{ this, PM_METRIC_IN_PRESENT_API };
            PM_END_FIXED_QUERY query{ session, 350 };

            struct Row { uint64_t timestamp; double timeInPresent; };
            std::vector<Row> frames;

            // we know the pid of interest in this etl file, track it
            const uint32_t pid = 19736;
            auto tracker = query.TrackProcess(pid, true, true);
            Assert::IsTrue(fixture_.service.has_value());
            const auto segmentName = pmon::tests::RequireFrameSegmentName(
                fixture_.service->QueryStatus().frameSegmentNames, pid);
            pmon::tests::WaitForFirstFrame(fixture_.GetCommonArgs().ctrlPipe, pid, segmentName,
                "backpressured-playback-3dm");

            const auto consume = [&] {
                return uint32_t(query.ForEachConsume(tracker, [&] {
                    frames.push_back(Row{
                        .timestamp = query.timestamp,
                        .timeInPresent = query.timeInPres,
                        });
                }));
            };

            // verify that backpressure works correctly to ensure no frames are lost
            std::this_thread::sleep_for(machine::ScaleWait(400ms));

            const auto count1 = consume();
            Logger::WriteMessage(std::format("count [{}]\n", count1).c_str());

            std::this_thread::sleep_for(machine::ScaleWait(400ms));

            const auto count2 = consume();
            Logger::WriteMessage(std::format("count [{}]\n", count2).c_str());

            std::this_thread::sleep_for(machine::ScaleWait(150ms));

            const auto count3 = consume();
            Logger::WriteMessage(std::format("count [{}]\n", count3).c_str());

            // output timestamp of each frame
            const auto outpath = fs::path{ outFolder_ } /
                std::format("legacy-frames-32m-{:%Y%m%d-%H%M%S}.csv", std::chrono::system_clock::now());
            Logger::WriteMessage(std::format("Writing output to: {}\n",
                fs::absolute(outpath).string()).c_str());

            std::ofstream frameFile{ outpath };
            frameFile << "timestamp,timeInPresent\n";
            for (const auto& r : frames) {
                frameFile << r.timestamp << ',' << r.timeInPresent << "\n";
            }

            Assert::AreEqual(2037u, count1 + count2 + count3);
        }
    };
    
    TEST_CLASS(LegacyBackpressuredPlaybackTests)
    {
        TestFixture fixture_;
    public:
        TEST_METHOD_INITIALIZE(Setup)
        {
            fixture_.Setup({
                "--etl-test-file"s, R"(..\..\Tests\AuxData\Data\P00HeaWin2080.etl)"s,
                });
        }
        TEST_METHOD_CLEANUP(Cleanup)
        {
            fixture_.Cleanup();
        }
        // make sure we get frames over time
        TEST_METHOD(ReadFrames)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };

            // set up a fast flush
            session.SetEtwFlushPeriod(8);
            // make sure the flush period propagates to the flusher thread
            std::this_thread::sleep_for(1ms);

            // setup query
            PM_BEGIN_FIXED_FRAME_QUERY(FQ)
                pmapi::FixedQueryElement timestamp{ this, PM_METRIC_CPU_START_QPC };
                pmapi::FixedQueryElement timeInPres{ this, PM_METRIC_IN_PRESENT_API };
            PM_END_FIXED_QUERY query{ session, 1'000 };

            struct Row { uint64_t timestamp; double timeInPresent; };
            std::vector<Row> frames;

            // we know the pid of interest in this etl file, track it
            const uint32_t pid = 12820;
            auto tracker = query.TrackProcess(pid, true, true);
            Assert::IsTrue(fixture_.service.has_value());
            const auto segmentName = pmon::tests::RequireFrameSegmentName(
                fixture_.service->QueryStatus().frameSegmentNames, pid);
            pmon::tests::WaitForFirstFrame(fixture_.GetCommonArgs().ctrlPipe, pid, segmentName,
                "legacy-backpressured-playback");

            const auto consume = [&] {
                return uint32_t(query.ForEachConsume(tracker, [&] {
                    frames.push_back(Row{
                        .timestamp = query.timestamp,
                        .timeInPresent = query.timeInPres,
                        });
                }));
            };

            // verify that backpressure works correctly to ensure no frames are lost
            const auto count1 = consume();
            Logger::WriteMessage(std::format("count [{}]\n", count1).c_str());

            std::this_thread::sleep_for(machine::ScaleWait(300ms));

            const auto count2 = consume();
            Logger::WriteMessage(std::format("count [{}]\n", count2).c_str());

            std::this_thread::sleep_for(machine::ScaleWait(500ms));

            const auto count3 = consume();
            Logger::WriteMessage(std::format("count [{}]\n", count3).c_str());

            // output timestamp of each frame
            const auto outpath = fs::path{ outFolder_ } /
                std::format("legacy-frames-{:%Y%m%d-%H%M%S}.csv", std::chrono::system_clock::now());
            Logger::WriteMessage(std::format("Writing output to: {}\n",
                fs::absolute(outpath).string()).c_str());

            std::ofstream frameFile{ outpath };
            frameFile << "timestamp,timeInPresent\n";
            for (const auto& r : frames) {
                frameFile << r.timestamp << ',' << r.timeInPresent << "\n";
            }

            const auto total = count1 + count2 + count3;
            // known issue with PresentData is that it sometimes outputs 24 rogue frames at
            // the end for P00; we can ignore these for the time being, issue added to board
            Logger::WriteMessage(std::format("Total frames: {}\n", total).c_str());
            Assert::IsTrue(total == 1902u);
        }
    };
}

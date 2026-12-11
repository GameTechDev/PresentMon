// Copyright (C) 2025 Intel Corporation
// SPDX-License-Identifier: MIT
#include "../CommonUtilities/win/WinAPI.h"
#include "CppUnitTest.h"
#include "FirstFrameWait.h"
#include "GpuMetricSelection.h"
#include "TestProcess.h"
#include "Folders.h"
#include "../CommonUtilities/test/MachineExpectations.h"

#include "../PresentMonAPIWrapper/PresentMonAPIWrapper.h"
#include "../PresentMonAPI2/Internal.h"
#include "../Interprocess/source/SystemDeviceId.h"
#include "../CommonUtilities/Meta.h"
#include "../CommonUtilities/mc/FrameMetricsMemberMap.h"

#include <cmath>
#include <chrono>
#include <format>
#include <string>
#include <type_traits>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace std::chrono_literals;

namespace IpcMcIntegrationTests
{
    namespace ipc = pmon::ipc;
    namespace util = pmon::util;
    namespace machine = pmon::util::test;

    class TestFixture : public CommonTestFixture
    {
    public:
        const CommonProcessArgs& GetCommonArgs() const override
        {
            static CommonProcessArgs args{
                .ctrlPipe = R"(\\.\pipe\pm-ipcmc-int-ctrl)",
                .shmNamePrefix = "pm_ipcmc_int",
                .logLevel = "verbose",
                .logVerboseModules = "ipc_sto met_use",
                .logFolder = logFolder_,
                .sampleClientMode = "NONE",
            };
            return args;
        }
    };

    static std::vector<PM_QUERY_ELEMENT> BuildUniversalFrameQueryElements_(const pmapi::intro::Root& intro)
    {
        std::vector<PM_QUERY_ELEMENT> elements;
        for (auto metric : intro.GetMetrics()) {
            if (!pmapi::intro::MetricTypeIsFrameEvent(metric.GetType())) {
                continue;
            }
            for (auto info : metric.GetDeviceMetricInfo()) {
                if (info.GetDevice().GetId() != ipc::kUniversalDeviceId) {
                    continue;
                }
                if (!info.IsAvailable()) {
                    break;
                }
                const uint32_t arraySize = info.GetArraySize();
                for (uint32_t index = 0; index < arraySize; ++index) {
                    elements.push_back(PM_QUERY_ELEMENT{
                        .metric = metric.GetId(),
                        .stat = PM_STAT_NONE,
                        .deviceId = ipc::kUniversalDeviceId,
                        .arrayIndex = index,
                        .dataOffset = 0,
                        .dataSize = 0,
                    });
                }
                break;
            }
        }
        return elements;
    }

    static std::optional<uint32_t> FindFirstGpuDeviceId_(const pmapi::intro::Root& intro)
    {
        for (auto device : intro.GetDevices()) {
            if (device.GetType() == PM_DEVICE_TYPE_GRAPHICS_ADAPTER) {
                return device.GetId();
            }
        }
        return std::nullopt;
    }

    static std::string GetVendorName_(const pmapi::intro::Root& intro, PM_DEVICE_VENDOR vendor)
    {
        return intro.FindEnumKey(PM_ENUM_DEVICE_VENDOR, (int)vendor).GetName();
    }

    static std::string GetDeviceName_(const pmapi::intro::Root& intro, uint32_t deviceId)
    {
        return intro.FindDevice(deviceId).GetName();
    }

    static std::vector<PM_QUERY_ELEMENT> BuildStaticFrameQueryElements_(uint32_t gpuDeviceId)
    {
        return {
            PM_QUERY_ELEMENT{
                .metric = PM_METRIC_CPU_NAME,
                .stat = PM_STAT_NONE,
                .deviceId = ipc::kSystemDeviceId,
                .arrayIndex = 0,
                .dataOffset = 0,
                .dataSize = 0,
            },
            PM_QUERY_ELEMENT{
                .metric = PM_METRIC_CPU_VENDOR,
                .stat = PM_STAT_NONE,
                .deviceId = ipc::kSystemDeviceId,
                .arrayIndex = 0,
                .dataOffset = 0,
                .dataSize = 0,
            },
            PM_QUERY_ELEMENT{
                .metric = PM_METRIC_GPU_NAME,
                .stat = PM_STAT_NONE,
                .deviceId = gpuDeviceId,
                .arrayIndex = 0,
                .dataOffset = 0,
                .dataSize = 0,
            },
            PM_QUERY_ELEMENT{
                .metric = PM_METRIC_GPU_VENDOR,
                .stat = PM_STAT_NONE,
                .deviceId = gpuDeviceId,
                .arrayIndex = 0,
                .dataOffset = 0,
                .dataSize = 0,
            },
            PM_QUERY_ELEMENT{
                .metric = PM_METRIC_GPU_MEM_SIZE,
                .stat = PM_STAT_NONE,
                .deviceId = gpuDeviceId,
                .arrayIndex = 0,
                .dataOffset = 0,
                .dataSize = 0,
            },
            PM_QUERY_ELEMENT{
                .metric = PM_METRIC_APPLICATION,
                .stat = PM_STAT_NONE,
                .deviceId = ipc::kUniversalDeviceId,
                .arrayIndex = 0,
                .dataOffset = 0,
                .dataSize = 0,
            },
        };
    }

    static const PM_QUERY_ELEMENT* FindQueryElement_(const std::vector<PM_QUERY_ELEMENT>& elements, PM_METRIC metric, uint32_t deviceId)
    {
        for (const auto& element : elements) {
            if (element.metric == metric && element.deviceId == deviceId) {
                return &element;
            }
        }
        return nullptr;
    }

    static std::string FormatQueryValue_(const pmapi::intro::Root& intro, const PM_QUERY_ELEMENT& element, const uint8_t* pBlob, bool usePolledType = false)
    {
        const auto metricView = intro.FindMetric(element.metric);
        const auto dataType = usePolledType
            ? metricView.GetDataTypeInfo().GetPolledType()
            : metricView.GetDataTypeInfo().GetFrameType();
        const uint8_t* pData = pBlob + (size_t)element.dataOffset;

        switch (dataType) {
        case PM_DATA_TYPE_UINT64:
            return std::format("{}", *reinterpret_cast<const uint64_t*>(pData));
        case PM_DATA_TYPE_INT32:
            return std::format("{}", *reinterpret_cast<const int32_t*>(pData));
        case PM_DATA_TYPE_UINT32:
            return std::format("{}", *reinterpret_cast<const uint32_t*>(pData));
        case PM_DATA_TYPE_DOUBLE:
            return std::format("{:.6f}", *reinterpret_cast<const double*>(pData));
        case PM_DATA_TYPE_ENUM:
        {
            const int enumValue = *reinterpret_cast<const int*>(pData);
            std::string enumName = "Unknown";
            try {
                enumName = intro.FindEnumKey(metricView.GetDataTypeInfo().GetEnumId(), enumValue).GetName();
            }
            catch (...) {
            }
            return std::format("{} ({})", enumName, enumValue);
        }
        case PM_DATA_TYPE_BOOL:
            return *reinterpret_cast<const bool*>(pData) ? "true" : "false";
        case PM_DATA_TYPE_STRING:
            return std::string(reinterpret_cast<const char*>(pData));
        case PM_DATA_TYPE_VOID:
        default:
            return "void";
        }
    }

    static bool IsMetricAvailableForDevice_(const pmapi::intro::Root& intro, PM_METRIC metricId, uint32_t deviceId, uint32_t arrayIndex = 0)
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

    static std::optional<PM_METRIC> FindGpuDynamicMetric_(const pmapi::intro::Root& intro, uint32_t gpuDeviceId)
    {
        if (const auto choice = pmon::tests::SelectAndLogGpuMetric(
            intro,
            gpuDeviceId,
            "IpcMcIntegrationTests.FindGpuDynamicMetric");
            choice.introspectionAvailable) {
            return choice.metric;
        }
        for (auto metric : intro.GetMetrics()) {
            if (metric.GetType() != PM_METRIC_TYPE_DYNAMIC &&
                metric.GetType() != PM_METRIC_TYPE_DYNAMIC_FRAME) {
                continue;
            }
            for (auto info : metric.GetDeviceMetricInfo()) {
                if (info.GetDevice().GetId() != gpuDeviceId) {
                    continue;
                }
                if (info.IsAvailable() && info.GetArraySize() > 0) {
                    return metric.GetId();
                }
                break;
            }
        }
        return std::nullopt;
    }

    static void LogFrameQueryResults_(const pmapi::intro::Root& intro, const std::vector<PM_QUERY_ELEMENT>& elements, const uint8_t* pBlob)
    {
        for (const auto& element : elements) {
            const auto metricView = intro.FindMetric(element.metric);
            const auto value = FormatQueryValue_(intro, element, pBlob);
            Logger::WriteMessage(std::format("{}, {}\n",
                metricView.Introspect().GetSymbol(),
                value).c_str());
        }
    }

    struct DynamicPairPollSummary_
    {
        uint32_t gpuPollsWithData = 0;
        uint32_t cpuPollsWithData = 0;
    };

    static DynamicPairPollSummary_ PollDynamicQueryPairAndLog_(
        const pmapi::intro::Root& intro,
        const char* phaseLabel,
        pmapi::DynamicQuery& gpuQuery,
        const std::vector<PM_QUERY_ELEMENT>& gpuElements,
        pmapi::DynamicQuery& cpuQuery,
        const std::vector<PM_QUERY_ELEMENT>& cpuElements,
        uint32_t pollCount,
        std::chrono::milliseconds interval)
    {
        auto gpuBlobs = gpuQuery.MakeBlobContainer(8);
        auto cpuBlobs = cpuQuery.MakeBlobContainer(8);
        DynamicPairPollSummary_ summary{};

        for (uint32_t i = 0; i < pollCount; ++i) {
            gpuQuery.Poll(gpuBlobs);
            const auto gpuCount = gpuBlobs.GetNumBlobsPopulated();
            Logger::WriteMessage(std::format("{} poll {} gpu blobs={}\n", phaseLabel, i, gpuCount).c_str());
            if (gpuCount > 0) {
                ++summary.gpuPollsWithData;
                Logger::WriteMessage(std::format("{} poll {} gpu values:\n", phaseLabel, i).c_str());
                LogFrameQueryResults_(intro, gpuElements, gpuBlobs[0]);
            }

            cpuQuery.Poll(cpuBlobs);
            const auto cpuCount = cpuBlobs.GetNumBlobsPopulated();
            Logger::WriteMessage(std::format("{} poll {} cpu blobs={}\n", phaseLabel, i, cpuCount).c_str());
            if (cpuCount > 0) {
                ++summary.cpuPollsWithData;
                Logger::WriteMessage(std::format("{} poll {} cpu values:\n", phaseLabel, i).c_str());
                LogFrameQueryResults_(intro, cpuElements, cpuBlobs[0]);
            }

            std::this_thread::sleep_for(interval);
        }

        return summary;
    }

    static void LogDynamicQueryResults_(const pmapi::intro::Root& intro, const std::vector<PM_QUERY_ELEMENT>& elements, const uint8_t* pBlob)
    {
        for (const auto& element : elements) {
            const auto metricView = intro.FindMetric(element.metric);
            const auto value = FormatQueryValue_(intro, element, pBlob, true);
            Logger::WriteMessage(std::format("{}, {}\n",
                metricView.Introspect().GetSymbol(),
                value).c_str());
        }
    }

    TEST_CLASS(IpcMcIntegrationTests)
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

        TEST_METHOD(InternalBuildInfoEndpointsAreIndependent)
        {
            pmon::api2::ComponentBuildInfo middlewareInfo{};
            Assert::IsTrue(pmGetMiddlewareBuildInfo_(&middlewareInfo) == PM_STATUS_SUCCESS);
            Assert::AreEqual(pmon::api2::kComponentBuildInfoVersion, middlewareInfo.version);
            Assert::IsTrue(middlewareInfo.productVersion[0] != '\0');
            Assert::IsTrue(std::string{ middlewareInfo.productVersion } != "unknown");
            Assert::IsTrue(middlewareInfo.buildId[0] != '\0');
            Assert::IsTrue(middlewareInfo.buildTime[0] != '\0');
            Assert::IsTrue(middlewareInfo.buildConfig[0] != '\0');
            Assert::IsTrue(pmGetMiddlewareBuildInfo_(nullptr) == PM_STATUS_BAD_ARGUMENT);

            auto olderCallerInfo = middlewareInfo;
            olderCallerInfo.version = pmon::api2::kComponentBuildInfoVersion - 1;
            Assert::IsTrue(pmGetMiddlewareBuildInfo_(&olderCallerInfo) ==
                PM_STATUS_MIDDLEWARE_VERSION_HIGH);

            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            pmon::api2::ComponentBuildInfo serviceInfo{};
            Assert::IsTrue(pmGetServiceBuildInfo_(session.GetHandle(), &serviceInfo) == PM_STATUS_SUCCESS);
            Assert::AreEqual(pmon::api2::kComponentBuildInfoVersion, serviceInfo.version);
            Assert::IsTrue(serviceInfo.productVersion[0] != '\0');
            Assert::IsTrue(serviceInfo.buildId[0] != '\0');
            Assert::IsTrue(serviceInfo.buildTime[0] != '\0');
            Assert::IsTrue(serviceInfo.buildConfig[0] != '\0');
            Assert::AreEqual(std::string{ middlewareInfo.buildId }, std::string{ serviceInfo.buildId });
            Assert::IsTrue(pmGetServiceBuildInfo_(session.GetHandle(), nullptr) == PM_STATUS_BAD_ARGUMENT);

            auto newerCallerInfo = serviceInfo;
            newerCallerInfo.version = pmon::api2::kComponentBuildInfoVersion + 1;
            Assert::IsTrue(pmGetServiceBuildInfo_(session.GetHandle(), &newerCallerInfo) ==
                PM_STATUS_MIDDLEWARE_VERSION_LOW);

            Assert::IsTrue(pmGetServiceBuildInfo_(nullptr, &serviceInfo) == PM_STATUS_SESSION_NOT_OPEN);
            Assert::IsTrue(pmGetMiddlewareBuildInfo_(&middlewareInfo) == PM_STATUS_SUCCESS);
            Assert::IsTrue(pmGetServiceBuildInfo_(session.GetHandle(), &serviceInfo) == PM_STATUS_SUCCESS);
        }

        TEST_METHOD(UniversalFrameQueryConsumesPresenterFrames)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            auto elements = BuildUniversalFrameQueryElements_(*intro);
            Logger::WriteMessage(std::format("Universal frame metrics: {}\n", elements.size()).c_str());
            Assert::IsTrue(!elements.empty(), L"No universal frame metrics found");

            auto query = session.RegisterFrameQuery(elements);

            auto presenter = fixture_.LaunchPresenter();
            session.SetEtwFlushPeriod(8);
            std::this_thread::sleep_for(1ms);
            auto tracker = session.TrackProcess(presenter.GetId());
            Assert::IsTrue(fixture_.service.has_value());
            const auto segmentName = pmon::tests::RequireFrameSegmentName(
                fixture_.service->QueryStatus().frameSegmentNames, presenter.GetId());
            pmon::tests::WaitForFirstFrame(
                fixture_.GetCommonArgs().ctrlPipe,
                presenter.GetId(),
                segmentName,
                "ipcmc-universal-frame-query");

            auto blobs = query.MakeBlobContainer(16);
            bool gotFrames = false;
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (std::chrono::steady_clock::now() < deadline) {
                query.Consume(tracker, blobs);
                if (blobs.GetNumBlobsPopulated() > 0) {
                    gotFrames = true;
                    Logger::WriteMessage("Universal frame query results:\n");
                    LogFrameQueryResults_(*intro, elements, blobs[0]);
                    break;
                }
                std::this_thread::sleep_for(25ms);
            }
            Assert::IsTrue(gotFrames, L"Expected frame query to consume frames");
        }

        TEST_METHOD(FrameQueryStaticMetricsAreFilled)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            const auto gpuDeviceId = FindFirstGpuDeviceId_(*intro);
            Assert::IsTrue(gpuDeviceId.has_value(), L"No GPU device found");

            auto elements = BuildUniversalFrameQueryElements_(*intro);
            auto staticElements = BuildStaticFrameQueryElements_(*gpuDeviceId);
            elements.insert(elements.end(), staticElements.begin(), staticElements.end());
            Logger::WriteMessage(std::format("Frame query metrics (with statics): {}\n", elements.size()).c_str());

            auto query = session.RegisterFrameQuery(elements);

            auto presenter = fixture_.LaunchPresenter();
            session.SetEtwFlushPeriod(8);
            std::this_thread::sleep_for(1ms);
            auto tracker = session.TrackProcess(presenter.GetId());
            Assert::IsTrue(fixture_.service.has_value());
            const auto segmentName = pmon::tests::RequireFrameSegmentName(
                fixture_.service->QueryStatus().frameSegmentNames, presenter.GetId());
            pmon::tests::WaitForFirstFrame(
                fixture_.GetCommonArgs().ctrlPipe,
                presenter.GetId(),
                segmentName,
                "ipcmc-static-frame-query");

            auto blobs = query.MakeBlobContainer(16);
            bool gotFrames = false;
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (std::chrono::steady_clock::now() < deadline) {
                query.Consume(tracker, blobs);
                if (blobs.GetNumBlobsPopulated() > 0) {
                    gotFrames = true;
                    Logger::WriteMessage("Frame query results with static metrics:\n");
                    LogFrameQueryResults_(*intro, elements, blobs[0]);
                    break;
                }
                std::this_thread::sleep_for(25ms);
            }
            Assert::IsTrue(gotFrames, L"Expected frame query to consume frames");

            const auto* cpuNameElement = FindQueryElement_(elements, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId);
            Assert::IsTrue(cpuNameElement != nullptr, L"CPU name element missing");
            const auto* cpuVendorElement = FindQueryElement_(elements, PM_METRIC_CPU_VENDOR, ipc::kSystemDeviceId);
            Assert::IsTrue(cpuVendorElement != nullptr, L"CPU vendor element missing");
            const auto* gpuNameElement = FindQueryElement_(elements, PM_METRIC_GPU_NAME, *gpuDeviceId);
            Assert::IsTrue(gpuNameElement != nullptr, L"GPU name element missing");
            const auto* gpuVendorElement = FindQueryElement_(elements, PM_METRIC_GPU_VENDOR, *gpuDeviceId);
            Assert::IsTrue(gpuVendorElement != nullptr, L"GPU vendor element missing");
            const auto* gpuMemSizeElement = FindQueryElement_(elements, PM_METRIC_GPU_MEM_SIZE, *gpuDeviceId);
            Assert::IsTrue(gpuMemSizeElement != nullptr, L"GPU memory size element missing");
            const auto* appNameElement = FindQueryElement_(elements, PM_METRIC_APPLICATION, ipc::kUniversalDeviceId);
            Assert::IsTrue(appNameElement != nullptr, L"Application element missing");

            const uint8_t* firstBlob = blobs[0];
            const auto cpuName = std::string(reinterpret_cast<const char*>(firstBlob + (size_t)cpuNameElement->dataOffset));
            const int cpuVendorValue = *reinterpret_cast<const int*>(firstBlob + (size_t)cpuVendorElement->dataOffset);
            const auto cpuVendorName = GetVendorName_(*intro, (PM_DEVICE_VENDOR)cpuVendorValue);
            const auto gpuName = std::string(reinterpret_cast<const char*>(firstBlob + (size_t)gpuNameElement->dataOffset));
            const int gpuVendorValue = *reinterpret_cast<const int*>(firstBlob + (size_t)gpuVendorElement->dataOffset);
            const auto gpuVendorName = GetVendorName_(*intro, (PM_DEVICE_VENDOR)gpuVendorValue);
            const auto gpuMemSize = *reinterpret_cast<const uint64_t*>(firstBlob + (size_t)gpuMemSizeElement->dataOffset);
            const auto appName = std::string(reinterpret_cast<const char*>(firstBlob + (size_t)appNameElement->dataOffset));

            machine::MeasurementSet measurements{ "IpcMcIntegrationTests.IpcMcIntegrationTests.FrameQueryStaticMetricsAreFilled" };
            measurements.AddGpuIdentity(*gpuDeviceId, GetDeviceName_(*intro, *gpuDeviceId));
            if (cpuName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId) ?
                    measurements.AddSystemUnavailable("PM_METRIC_CPU_NAME") :
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_NAME");
            }
            else {
                measurements.AddSystem("PM_METRIC_CPU_NAME", cpuName);
            }
            if (cpuVendorName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_VENDOR, ipc::kSystemDeviceId) ?
                    measurements.AddSystemUnavailable("PM_METRIC_CPU_VENDOR") :
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_VENDOR");
            }
            else {
                measurements.AddSystem("PM_METRIC_CPU_VENDOR", cpuVendorName);
            }
            if (gpuName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_GPU_NAME, *gpuDeviceId) ?
                    measurements.AddGpuUnavailable(*gpuDeviceId, "PM_METRIC_GPU_NAME") :
                    measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, "PM_METRIC_GPU_NAME");
            }
            else {
                measurements.AddGpu(*gpuDeviceId, "PM_METRIC_GPU_NAME", gpuName);
            }
            if (gpuVendorName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_GPU_VENDOR, *gpuDeviceId) ?
                    measurements.AddGpuUnavailable(*gpuDeviceId, "PM_METRIC_GPU_VENDOR") :
                    measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, "PM_METRIC_GPU_VENDOR");
            }
            else {
                measurements.AddGpu(*gpuDeviceId, "PM_METRIC_GPU_VENDOR", gpuVendorName);
            }
            if (gpuMemSize == 0) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_GPU_MEM_SIZE, *gpuDeviceId) ?
                    measurements.AddGpuUnavailable(*gpuDeviceId, "PM_METRIC_GPU_MEM_SIZE") :
                    measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, "PM_METRIC_GPU_MEM_SIZE");
            }
            else {
                measurements.AddGpu(*gpuDeviceId, "PM_METRIC_GPU_MEM_SIZE", (double)gpuMemSize);
            }
            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
            Assert::IsTrue(appName == "PresentBench2.exe", L"Unexpected application name");
        }

        TEST_METHOD(StaticQueryReturnsExpectedValues)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            const auto gpuDeviceId = FindFirstGpuDeviceId_(*intro);
            Assert::IsTrue(gpuDeviceId.has_value(), L"No GPU device found");

            auto presenter = fixture_.LaunchPresenter();
            auto tracker = session.TrackProcess(presenter.GetId());

            const auto cpuName = pmapi::PollStatic(session, tracker, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId)
                .As<std::string>();
            Logger::WriteMessage(std::format("CPU name: {}\n", cpuName).c_str());

            const auto cpuVendor = pmapi::PollStatic(session, tracker, PM_METRIC_CPU_VENDOR, ipc::kSystemDeviceId)
                .As<PM_DEVICE_VENDOR>();
            const auto cpuVendorName = GetVendorName_(*intro, cpuVendor);
            Logger::WriteMessage(std::format("CPU vendor: {}\n", cpuVendorName).c_str());

            const auto gpuName = pmapi::PollStatic(session, tracker, PM_METRIC_GPU_NAME, *gpuDeviceId)
                .As<std::string>();
            const auto gpuVendor = pmapi::PollStatic(session, tracker, PM_METRIC_GPU_VENDOR, *gpuDeviceId)
                .As<PM_DEVICE_VENDOR>();
            const auto gpuMemSize = pmapi::PollStatic(session, tracker, PM_METRIC_GPU_MEM_SIZE, *gpuDeviceId)
                .As<uint64_t>();
            Logger::WriteMessage(std::format("GPU name: {}\n", gpuName).c_str());
            const auto gpuVendorName = GetVendorName_(*intro, gpuVendor);
            Logger::WriteMessage(std::format("GPU vendor: {}\n", gpuVendorName).c_str());
            Logger::WriteMessage(std::format("GPU memory size: {}\n", gpuMemSize).c_str());

            const auto appName = pmapi::PollStatic(session, tracker, PM_METRIC_APPLICATION).As<std::string>();
            Logger::WriteMessage(std::format("Application name: {}\n", appName).c_str());

            machine::MeasurementSet measurements{ "IpcMcIntegrationTests.IpcMcIntegrationTests.StaticQueryReturnsExpectedValues" };
            measurements.AddGpuIdentity(*gpuDeviceId, GetDeviceName_(*intro, *gpuDeviceId));
            if (cpuName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId) ?
                    measurements.AddSystemUnavailable("PM_METRIC_CPU_NAME") :
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_NAME");
            }
            else {
                measurements.AddSystem("PM_METRIC_CPU_NAME", cpuName);
            }
            if (cpuVendorName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_VENDOR, ipc::kSystemDeviceId) ?
                    measurements.AddSystemUnavailable("PM_METRIC_CPU_VENDOR") :
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_VENDOR");
            }
            else {
                measurements.AddSystem("PM_METRIC_CPU_VENDOR", cpuVendorName);
            }
            if (gpuName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_GPU_NAME, *gpuDeviceId) ?
                    measurements.AddGpuUnavailable(*gpuDeviceId, "PM_METRIC_GPU_NAME") :
                    measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, "PM_METRIC_GPU_NAME");
            }
            else {
                measurements.AddGpu(*gpuDeviceId, "PM_METRIC_GPU_NAME", gpuName);
            }
            if (gpuVendorName.empty()) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_GPU_VENDOR, *gpuDeviceId) ?
                    measurements.AddGpuUnavailable(*gpuDeviceId, "PM_METRIC_GPU_VENDOR") :
                    measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, "PM_METRIC_GPU_VENDOR");
            }
            else {
                measurements.AddGpu(*gpuDeviceId, "PM_METRIC_GPU_VENDOR", gpuVendorName);
            }
            if (gpuMemSize == 0) {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_GPU_MEM_SIZE, *gpuDeviceId) ?
                    measurements.AddGpuUnavailable(*gpuDeviceId, "PM_METRIC_GPU_MEM_SIZE") :
                    measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, "PM_METRIC_GPU_MEM_SIZE");
            }
            else {
                measurements.AddGpu(*gpuDeviceId, "PM_METRIC_GPU_MEM_SIZE", (double)gpuMemSize);
            }
            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
            Assert::IsTrue(appName == "PresentBench2.exe", L"Unexpected application name");
        }

        TEST_METHOD(DynamicQueryWithoutTrackedProcessPollsNonFrameMetrics)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            const auto gpuDeviceId = FindFirstGpuDeviceId_(*intro);
            Assert::IsTrue(gpuDeviceId.has_value(), L"No GPU device found");

            const auto gpuMetricChoices = pmon::tests::SelectAndLogGpuMetrics(
                *intro,
                *gpuDeviceId,
                2,
                "IpcMcIntegrationTests.DynamicQueryWithoutTrackedProcessPollsNonFrameMetrics");

            std::vector<PM_QUERY_ELEMENT> elements;
            if (IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId)) {
                elements.push_back(PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_CPU_UTILIZATION,
                    .stat = PM_STAT_AVG,
                    .deviceId = ipc::kSystemDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                    });
            }
            for (const auto& choice : gpuMetricChoices) {
                if (choice.introspectionAvailable) {
                    elements.push_back(PM_QUERY_ELEMENT{
                        .metric = choice.metric,
                        .stat = PM_STAT_AVG,
                        .deviceId = *gpuDeviceId,
                        .arrayIndex = 0,
                        .dataOffset = 0,
                        .dataSize = 0,
                        });
                }
            }
            elements.insert(elements.end(), {
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_CPU_NAME,
                    .stat = PM_STAT_NONE,
                    .deviceId = ipc::kSystemDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
            });

            Logger::WriteMessage("Polling pid=0 with selected GPU non-frame metrics\n");

            session.SetTelemetryPollingPeriod(ipc::kSystemDeviceId, 50);
            session.SetTelemetryPollingPeriod(*gpuDeviceId, 50);

            auto query = session.RegisterDynamicQuery(elements, 1000.0, 101.0);
            auto blobs = query.MakeBlobContainer(4);
            const auto* cpuNameElement = FindQueryElement_(elements, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId);
            Assert::IsTrue(cpuNameElement != nullptr, L"CPU name static element missing");

            bool gotBlob = false;
            uint32_t pollsWithData = 0;
            uint32_t pollCount = 0;
            std::string cpuName;
            const std::string gpuName = GetDeviceName_(*intro, *gpuDeviceId);
            const auto runDuration = machine::ScaleWait(1500ms);
            const auto pollPeriod = 50ms;
            const auto start = std::chrono::steady_clock::now();
            auto nextPollTime = start;
            while (std::chrono::steady_clock::now() - start < runDuration) {
                ++pollCount;
                query.Poll(blobs);
                const auto numPopulated = blobs.GetNumBlobsPopulated();
                Logger::WriteMessage(std::format("Poll {}: blobs populated={}\n", pollCount, numPopulated).c_str());
                if (numPopulated > 0) {
                    ++pollsWithData;
                    gotBlob = true;
                    Logger::WriteMessage("Poll data:\n");
                    LogDynamicQueryResults_(*intro, elements, blobs[0]);
                    cpuName = std::string(reinterpret_cast<const char*>(blobs[0] + (size_t)cpuNameElement->dataOffset));
                }
                nextPollTime += pollPeriod;
                std::this_thread::sleep_until(nextPollTime);
            }

            Logger::WriteMessage(std::format(
                "Polling summary: polls={}, polls_with_data={}\n", pollCount, pollsWithData).c_str());

            const auto* cpuUtilElement = FindQueryElement_(elements, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId);
            machine::MeasurementSet measurements{ "IpcMcIntegrationTests.IpcMcIntegrationTests.DynamicQueryWithoutTrackedProcessPollsNonFrameMetrics" };
            measurements.AddGpuIdentity(*gpuDeviceId, gpuName);
            if (gotBlob) {
                const uint8_t* firstBlob = blobs[0];
                if (cpuUtilElement != nullptr) {
                    measurements.AddSystem("PM_METRIC_CPU_UTILIZATION",
                        *reinterpret_cast<const double*>(firstBlob + (size_t)cpuUtilElement->dataOffset));
                }
                else {
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_UTILIZATION");
                }
                for (const auto& choice : gpuMetricChoices) {
                    const auto* element = FindQueryElement_(elements, choice.metric, *gpuDeviceId);
                    if (element != nullptr) {
                        measurements.AddGpu(*gpuDeviceId, choice.symbol,
                            *reinterpret_cast<const double*>(firstBlob + (size_t)element->dataOffset));
                    }
                    else {
                        measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, choice.symbol);
                    }
                }
                if (cpuName.empty()) {
                    IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId) ?
                        measurements.AddSystemUnavailable("PM_METRIC_CPU_NAME") :
                        measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_NAME");
                }
                else {
                    measurements.AddSystem("PM_METRIC_CPU_NAME", cpuName);
                }
            }
            else {
                IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId) ?
                    measurements.AddSystemUnavailable("PM_METRIC_CPU_UTILIZATION") :
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_UTILIZATION");
                for (const auto& choice : gpuMetricChoices) {
                    choice.introspectionAvailable ?
                        measurements.AddGpuUnavailable(*gpuDeviceId, choice.symbol) :
                        measurements.AddGpuIntrospectionUnavailable(*gpuDeviceId, choice.symbol);
                }
                IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_NAME, ipc::kSystemDeviceId) ?
                    measurements.AddSystemUnavailable("PM_METRIC_CPU_NAME") :
                    measurements.AddSystemIntrospectionUnavailable("PM_METRIC_CPU_NAME");
            }
            measurements.AppendToSharedFile();
            const auto expectations = machine::ExpectationStore::Load();
            expectations.AssertMeasurements(measurements);
            Logger::WriteMessage(std::format("Polled CPU name (pid=0): {}\n", cpuName).c_str());
            Logger::WriteMessage(std::format("Introspected GPU name (pid=0): {}\n", gpuName).c_str());
        }

        TEST_METHOD(DynamicQueryWithoutTrackedProcessRejectsFrameMetric)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            const auto gpuDeviceId = FindFirstGpuDeviceId_(*intro);
            Assert::IsTrue(gpuDeviceId.has_value(), L"No GPU device found");

            const auto gpuMetricChoices = pmon::tests::SelectAndLogGpuMetrics(
                *intro,
                *gpuDeviceId,
                2,
                "IpcMcIntegrationTests.DynamicQueryWithoutTrackedProcessRejectsFrameMetric");

            std::vector<PM_QUERY_ELEMENT> elements;
            if (IsMetricAvailableForDevice_(*intro, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId)) {
                elements.push_back(PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_CPU_UTILIZATION,
                    .stat = PM_STAT_AVG,
                    .deviceId = ipc::kSystemDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                    });
            }
            for (const auto& choice : gpuMetricChoices) {
                if (choice.introspectionAvailable) {
                    elements.push_back(PM_QUERY_ELEMENT{
                        .metric = choice.metric,
                        .stat = PM_STAT_AVG,
                        .deviceId = *gpuDeviceId,
                        .arrayIndex = 0,
                        .dataOffset = 0,
                        .dataSize = 0,
                        });
                }
            }
            elements.insert(elements.end(), {
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_CPU_NAME,
                    .stat = PM_STAT_NONE,
                    .deviceId = ipc::kSystemDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_CPU_FRAME_TIME,
                    .stat = PM_STAT_AVG,
                    .deviceId = ipc::kUniversalDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
            });

            Logger::WriteMessage(
                "Polling pid=0 with metrics including frame data: cpu_frame_time\n");

            auto query = session.RegisterDynamicQuery(elements, 1000.0, 0.0);
            auto blobs = query.MakeBlobContainer(4);

            bool gotExpectedException = false;
            try {
                query.Poll(blobs);
            }
            catch (const pmapi::ApiErrorException& e) {
                gotExpectedException = true;
                Logger::WriteMessage(std::format(
                    "Poll threw ApiErrorException as expected; status={}\n", (int)e.GetCode()).c_str());
            }

            Assert::IsTrue(gotExpectedException,
                L"Expected pid=0 dynamic poll to fail when frame metric is included");
        }

        TEST_METHOD(FrameGenerationMultiplierBindsDynamicFullStats)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            Assert::IsTrue(IsMetricAvailableForDevice_(*intro, PM_METRIC_FRAME_GENERATION_MULTIPLIER, ipc::kUniversalDeviceId),
                L"Expected frame generation multiplier to be available on universal device");

            const PM_STAT stats[] = {
                PM_STAT_NEWEST_POINT,
                PM_STAT_MID_POINT,
                PM_STAT_AVG,
                PM_STAT_MIN,
                PM_STAT_MAX,
                PM_STAT_PERCENTILE_01,
                PM_STAT_PERCENTILE_05,
                PM_STAT_PERCENTILE_10,
                PM_STAT_PERCENTILE_90,
                PM_STAT_PERCENTILE_95,
                PM_STAT_PERCENTILE_99,
            };

            for (const auto stat : stats) {
                std::vector<PM_QUERY_ELEMENT> elements{
                    PM_QUERY_ELEMENT{
                        .metric = PM_METRIC_FRAME_GENERATION_MULTIPLIER,
                        .stat = stat,
                        .deviceId = ipc::kUniversalDeviceId,
                        .arrayIndex = 0,
                        .dataOffset = 0,
                        .dataSize = 0,
                    },
                };
                Logger::WriteMessage(std::format("Registering dynamic MFG query with stat={}\n", (int)stat).c_str());
                auto query = session.RegisterDynamicQuery(elements, 1000.0, 0.0);
                Assert::IsTrue((bool)query, L"Expected dynamic MFG query registration to succeed");
            }
        }

        TEST_METHOD(FrameGenerationMultiplierRejectedInFrameQuery)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            std::vector<PM_QUERY_ELEMENT> elements{
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_FRAME_GENERATION_MULTIPLIER,
                    .stat = PM_STAT_NONE,
                    .deviceId = ipc::kUniversalDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
            };

            bool gotExpectedException = false;
            try {
                session.RegisterFrameQuery(elements);
            }
            catch (const pmapi::ApiErrorException& e) {
                gotExpectedException = e.GetCode() == PM_STATUS_QUERY_MALFORMED;
                Logger::WriteMessage(std::format(
                    "Frame query registration threw ApiErrorException; status={}\n", (int)e.GetCode()).c_str());
            }

            Assert::IsTrue(gotExpectedException,
                L"Expected frame query registration to fail with PM_STATUS_QUERY_MALFORMED for dynamic-only MFG");
        }

        TEST_METHOD(UniversalNonStaticMetricsMapToFrameMetrics)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            std::vector<PM_METRIC> metricsToCheck;
            for (auto metricView : intro->GetMetrics()) {
                if (metricView.GetType() == PM_METRIC_TYPE_STATIC) {
                    continue;
                }

                bool hasUniversalDevice = false;
                for (auto info : metricView.GetDeviceMetricInfo()) {
                    if (info.GetDevice().GetId() == ipc::kUniversalDeviceId) {
                        hasUniversalDevice = true;
                        break;
                    }
                }

                if (hasUniversalDevice) {
                    metricsToCheck.push_back(metricView.GetId());
                }
            }

            Logger::WriteMessage(std::format("Universal non-static metrics to map: {}\n", metricsToCheck.size()).c_str());
            Assert::IsTrue(!metricsToCheck.empty(), L"No universal non-static metrics found");

            size_t failedMappings = 0;
            for (auto metricId : metricsToCheck) {
                const auto metricView = intro->FindMetric(metricId);
                const auto symbol = metricView.Introspect().GetSymbol();
                const bool mapped = util::DispatchEnumValue<PM_METRIC, int(PM_METRIC_COUNT_)>(
                    metricId,
                    [&]<PM_METRIC Metric>() -> bool {
                        if constexpr (util::metrics::HasFrameMetricMember<Metric>) {
                            constexpr auto memberPtr = util::metrics::FrameMetricMember<Metric>::member;
                            using MemberInfo = util::MemberPointerInfo<decltype(memberPtr)>;
                            return std::is_same_v<typename MemberInfo::StructType, pmon::util::metrics::FrameMetrics>;
                        }
                        return false;
                    },
                    false);
                Logger::WriteMessage(std::format("Metric {}: {}\n", symbol, mapped ? "ok" : "*FAIL !! MISSING").c_str());
                if (!mapped) {
                    ++failedMappings;
                }
            }

            if (failedMappings > 0) {
                Logger::WriteMessage(std::format("Unmapped universal non-static metrics: {}\n", failedMappings).c_str());
            }

            Assert::IsTrue(failedMappings == 0, L"FrameMetricsMemberMap missing universal non-static metrics");
        }

        TEST_METHOD(PsoCompileMetricsAreDynamicFrame)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            const PM_METRIC psoMetrics[] = {
                PM_METRIC_PSO_COMPILE_COUNT,
                PM_METRIC_PSO_COMPILE_TIME,
                PM_METRIC_PSO_COMPILE_BUSY_PERCENT,
            };

            for (auto metricId : psoMetrics) {
                const auto metricView = intro->FindMetric(metricId);
                Assert::IsTrue(metricView.GetType() == PM_METRIC_TYPE_DYNAMIC_FRAME);
            }
        }

        TEST_METHOD(SimulationMetricsAreDynamicWithSharedMarkerMapping)
        {
            pmapi::Session session{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro = session.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro);

            const auto fpsView = intro->FindMetric(PM_METRIC_SIMULATION_FPS);
            Assert::IsTrue(fpsView.GetType() == PM_METRIC_TYPE_DYNAMIC);
            Assert::IsTrue(fpsView.GetUnit() == PM_UNIT_FPS);

            const auto frameTimeView = intro->FindMetric(PM_METRIC_SIMULATION_FRAME_TIME);
            Assert::IsTrue(frameTimeView.GetType() == PM_METRIC_TYPE_DYNAMIC);
            Assert::IsTrue(frameTimeView.GetUnit() == PM_UNIT_MILLISECONDS);

            constexpr auto fpsMemberPtr = util::metrics::FrameMetricMember<PM_METRIC_SIMULATION_FPS>::member;
            constexpr auto frameTimeMemberPtr =
                util::metrics::FrameMetricMember<PM_METRIC_SIMULATION_FRAME_TIME>::member;
            using FpsMemberInfo = util::MemberPointerInfo<decltype(fpsMemberPtr)>;
            using FrameTimeMemberInfo = util::MemberPointerInfo<decltype(frameTimeMemberPtr)>;
            Assert::IsTrue(std::is_same_v<typename FpsMemberInfo::StructType, pmon::util::metrics::FrameMetrics>);
            Assert::IsTrue(std::is_same_v<typename FrameTimeMemberInfo::StructType, pmon::util::metrics::FrameMetrics>);
            Assert::IsTrue(fpsMemberPtr == &pmon::util::metrics::FrameMetrics::msBetweenSimStarts);
            Assert::IsTrue(frameTimeMemberPtr == &pmon::util::metrics::FrameMetrics::msBetweenSimStarts);

            const auto reciprocation = util::metrics::GetReciprocationFactor<PM_METRIC_SIMULATION_FPS>();
            Assert::IsTrue(reciprocation.has_value());
            Assert::AreEqual(1000., *reciprocation, 0.0);
            Assert::IsFalse(
                util::metrics::GetReciprocationFactor<PM_METRIC_SIMULATION_FRAME_TIME>().has_value());

            std::vector<PM_QUERY_ELEMENT> elements{
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_SIMULATION_FPS,
                    .stat = PM_STAT_AVG,
                    .deviceId = ipc::kUniversalDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_SIMULATION_FRAME_TIME,
                    .stat = PM_STAT_AVG,
                    .deviceId = ipc::kUniversalDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
            };
            auto query = session.RegisterDynamicQuery(elements, 500.0, 0.0);

            auto presenter = fixture_.LaunchPresenter();
            session.SetEtwFlushPeriod(8);
            std::this_thread::sleep_for(1ms);
            auto tracker = session.TrackProcess(presenter.GetId());
            Assert::IsTrue(fixture_.service.has_value());
            const auto segmentName = pmon::tests::RequireFrameSegmentName(
                fixture_.service->QueryStatus().frameSegmentNames, presenter.GetId());
            pmon::tests::WaitForFirstFrame(
                fixture_.GetCommonArgs().ctrlPipe,
                presenter.GetId(),
                segmentName,
                "ipcmc-simulation-metrics",
                pmon::tests::DefaultFirstFrameWaitLimit,
                10);

            auto blobs = query.MakeBlobContainer(4);
            bool gotSimulationMetrics = false;
            double simulationFps = 0.0;
            double simulationFrameTime = 0.0;
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (!gotSimulationMetrics && std::chrono::steady_clock::now() < deadline) {
                query.Poll(tracker, blobs);
                if (blobs.GetNumBlobsPopulated() > 0) {
                    simulationFps = *reinterpret_cast<const double*>(
                        blobs[0] + (size_t)elements[0].dataOffset);
                    simulationFrameTime = *reinterpret_cast<const double*>(
                        blobs[0] + (size_t)elements[1].dataOffset);
                    Logger::WriteMessage(std::format(
                        "PB2 simulation FPS avg={:.3f}, frame time avg={:.3f} ms\n",
                        simulationFps, simulationFrameTime).c_str());
                    gotSimulationMetrics =
                        std::isfinite(simulationFps) && simulationFps > 0.0 &&
                        std::isfinite(simulationFrameTime) && simulationFrameTime > 0.0;
                }
                if (!gotSimulationMetrics) {
                    std::this_thread::sleep_for(25ms);
                }
            }
            Assert::IsTrue(gotSimulationMetrics,
                L"Expected positive simulation metrics from PresentBench2 simulation-start markers");
            Assert::AreEqual(1000., simulationFps * simulationFrameTime, 0.01);
        }
    };

    TEST_CLASS(MultiSessionDynamicQueryTests)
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

        TEST_METHOD(RegisterAndPollDynamicQueriesAcrossSessionTeardown)
        {
            pmapi::Session session1{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro1 = session1.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro1);

            const auto gpuDeviceId = FindFirstGpuDeviceId_(*intro1);
            Assert::IsTrue(gpuDeviceId.has_value(), L"No GPU device found");
            const auto gpuMetric = FindGpuDynamicMetric_(*intro1, *gpuDeviceId);
            Assert::IsTrue(gpuMetric.has_value(), L"No dynamic GPU metric available");
            Assert::IsTrue(IsMetricAvailableForDevice_(*intro1, PM_METRIC_CPU_UTILIZATION, ipc::kSystemDeviceId, 0),
                L"CPU utilization metric unavailable for system device");

            Logger::WriteMessage(std::format("Using gpu metric {} on device {}\n",
                intro1->FindMetric(*gpuMetric).Introspect().GetSymbol(),
                *gpuDeviceId).c_str());

            std::vector<PM_QUERY_ELEMENT> gpuElements{
                PM_QUERY_ELEMENT{
                    .metric = *gpuMetric,
                    .stat = PM_STAT_AVG,
                    .deviceId = *gpuDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
            };
            std::vector<PM_QUERY_ELEMENT> cpuElements{
                PM_QUERY_ELEMENT{
                    .metric = PM_METRIC_CPU_UTILIZATION,
                    .stat = PM_STAT_AVG,
                    .deviceId = ipc::kSystemDeviceId,
                    .arrayIndex = 0,
                    .dataOffset = 0,
                    .dataSize = 0,
                },
            };

            session1.SetTelemetryPollingPeriod(*gpuDeviceId, 100);
            session1.SetTelemetryPollingPeriod(ipc::kSystemDeviceId, 100);

            auto gpuQuery1 = session1.RegisterDynamicQuery(gpuElements);
            auto cpuQuery1 = session1.RegisterDynamicQuery(cpuElements);

            std::this_thread::sleep_for(150ms);
            const auto firstPass = PollDynamicQueryPairAndLog_(*intro1, "session1", gpuQuery1, gpuElements, cpuQuery1, cpuElements, 4, 100ms);
            Logger::WriteMessage(std::format("session1 summary: gpu_with_data={}, cpu_with_data={}\n",
                firstPass.gpuPollsWithData, firstPass.cpuPollsWithData).c_str());

            pmapi::Session session2{ fixture_.GetCommonArgs().ctrlPipe };
            auto intro2 = session2.GetIntrospectionRoot();
            Assert::IsTrue((bool)intro2);

            gpuQuery1.Reset();
            cpuQuery1.Reset();
            session1.Reset();
            Logger::WriteMessage("Session1 destroyed after session2 creation\n");

            session2.SetTelemetryPollingPeriod(*gpuDeviceId, 100);
            session2.SetTelemetryPollingPeriod(ipc::kSystemDeviceId, 100);

            auto gpuQuery2 = session2.RegisterDynamicQuery(gpuElements);
            auto cpuQuery2 = session2.RegisterDynamicQuery(cpuElements);

            std::this_thread::sleep_for(150ms);
            const auto secondPass = PollDynamicQueryPairAndLog_(*intro2, "session2", gpuQuery2, gpuElements, cpuQuery2, cpuElements, 4, 100ms);
            Logger::WriteMessage(std::format("session2 summary: gpu_with_data={}, cpu_with_data={}\n",
                secondPass.gpuPollsWithData, secondPass.cpuPollsWithData).c_str());

            Assert::IsTrue(secondPass.gpuPollsWithData > 0, L"Expected GPU dynamic query to return data in second session");
            Assert::IsTrue(secondPass.cpuPollsWithData > 0, L"Expected CPU dynamic query to return data in second session");
        }
    };
}

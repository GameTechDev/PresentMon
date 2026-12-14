// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT
#include <CppUnitTest.h>
#include <Interprocess/source/MetricCapabilities.h>
#include <Interprocess/source/metadata/EnumUnit.h>
#include <Interprocess/source/metadata/MetricList.h>
#include <Interprocess/source/metadata/UnitList.h>
#include <Core/source/pmon/metric/MetricFetcher.h>
#include <PresentMonAPI2/PresentMonAPI.h>
#include <string>
#include <string_view>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace MetricCapabilitiesTests
{
    TEST_CLASS(MetricCapabilitiesMergeTests)
    {
    public:
        TEST_METHOD(AvailableFromEitherSideWinsWithLargerArraySize)
        {
            pmon::ipc::MetricCapabilities base;
            base.Set(PM_METRIC_GPU_POWER, 1, PM_METRIC_AVAILABILITY_NOT_EXPORTED_BY_SOURCE);

            pmon::ipc::MetricCapabilities incoming;
            incoming.Set(PM_METRIC_GPU_POWER, 3, PM_METRIC_AVAILABILITY_AVAILABLE);

            base.Merge(incoming);

            Assert::AreEqual((size_t)3, base.Check(PM_METRIC_GPU_POWER));
            const auto entry = base.Lookup(PM_METRIC_GPU_POWER);
            Assert::IsTrue(entry.has_value());
            Assert::AreEqual((int)PM_METRIC_AVAILABILITY_AVAILABLE, (int)entry->availability);
        }

        TEST_METHOD(NonAvailableFillsMissingMetric)
        {
            pmon::ipc::MetricCapabilities base;

            pmon::ipc::MetricCapabilities incoming;
            incoming.Set(PM_METRIC_GPU_VOLTAGE, 0, PM_METRIC_AVAILABILITY_NOT_SUPPORTED_BY_DEVICE);

            base.Merge(incoming);

            const auto entry = base.Lookup(PM_METRIC_GPU_VOLTAGE);
            Assert::IsTrue(entry.has_value());
            Assert::AreEqual((int)PM_METRIC_AVAILABILITY_NOT_SUPPORTED_BY_DEVICE, (int)entry->availability);
            Assert::AreEqual((size_t)0, base.Check(PM_METRIC_GPU_VOLTAGE));
        }

        TEST_METHOD(ExistingAvailableNotDowngradedByNonAvailable)
        {
            pmon::ipc::MetricCapabilities base;
            base.Set(PM_METRIC_GPU_FREQUENCY, 2, PM_METRIC_AVAILABILITY_AVAILABLE);

            pmon::ipc::MetricCapabilities incoming;
            incoming.Set(PM_METRIC_GPU_FREQUENCY, 0, PM_METRIC_AVAILABILITY_NOT_EXPORTED_BY_SOURCE);

            base.Merge(incoming);

            Assert::AreEqual((size_t)2, base.Check(PM_METRIC_GPU_FREQUENCY));
            const auto entry = base.Lookup(PM_METRIC_GPU_FREQUENCY);
            Assert::IsTrue(entry.has_value());
            Assert::AreEqual((int)PM_METRIC_AVAILABILITY_AVAILABLE, (int)entry->availability);
        }

        TEST_METHOD(NonAvailableReplacesOtherNonAvailable)
        {
            pmon::ipc::MetricCapabilities base;
            base.Set(PM_METRIC_GPU_TEMPERATURE, 0, PM_METRIC_AVAILABILITY_NOT_EXPORTED_BY_SOURCE);

            pmon::ipc::MetricCapabilities incoming;
            incoming.Set(PM_METRIC_GPU_TEMPERATURE, 0, PM_METRIC_AVAILABILITY_NOT_SUPPORTED_BY_DEVICE);

            base.Merge(incoming);

            const auto entry = base.Lookup(PM_METRIC_GPU_TEMPERATURE);
            Assert::IsTrue(entry.has_value());
            Assert::AreEqual((int)PM_METRIC_AVAILABILITY_NOT_SUPPORTED_BY_DEVICE, (int)entry->availability);
        }
    };

    TEST_CLASS(FrameGenerationMultiplierMetadataTests)
    {
    public:
        TEST_METHOD(ApiVersionIncludesMultiplierMetric)
        {
            Assert::AreEqual(3, (int)PM_API_VERSION_MAJOR);
            Assert::AreEqual(6, (int)PM_API_VERSION_MINOR);
        }

        TEST_METHOD(MultiplierUnitRegisteredAsSelfBaseWithUnitScale)
        {
            bool found = false;
#define X_MULT_UNIT_(unit, baseUnit, scale) \
            if ((unit) == PM_UNIT_MULTIPLIER) { \
                found = true; \
                Assert::AreEqual((int)PM_UNIT_MULTIPLIER, (int)(baseUnit)); \
                Assert::AreEqual(1.0, (double)(scale)); \
            }
            UNIT_LIST(X_MULT_UNIT_)
#undef X_MULT_UNIT_
            Assert::IsTrue(found);
        }

        TEST_METHOD(MultiplierUnitEnumKeyHasShortNameX)
        {
            bool found = false;
#define X_MULT_KEY_(enum_frag, key_frag, name, short_name, description) \
            if (std::string_view(#key_frag) == "MULTIPLIER") { \
                found = true; \
                Assert::IsTrue(std::string(short_name) == "X"); \
            }
            ENUM_KEY_LIST_UNIT(X_MULT_KEY_)
#undef X_MULT_KEY_
            Assert::IsTrue(found);
        }

        TEST_METHOD(MetricRegisteredAsDynamicDoubleIndependentMultiplier)
        {
            bool found = false;
#define X_MFG_METRIC_(metric, metricType, unit, dataPolled, dataFrame, enumId, deviceType, ...) \
            if ((metric) == PM_METRIC_FRAME_GENERATION_MULTIPLIER) { \
                found = true; \
                Assert::AreEqual((int)PM_METRIC_TYPE_DYNAMIC, (int)(metricType)); \
                Assert::AreEqual((int)PM_UNIT_MULTIPLIER, (int)(unit)); \
                Assert::AreEqual((int)PM_DATA_TYPE_DOUBLE, (int)(dataPolled)); \
                Assert::AreEqual((int)PM_DATA_TYPE_DOUBLE, (int)(dataFrame)); \
                Assert::AreEqual((int)PM_DEVICE_TYPE_INDEPENDENT, (int)(deviceType)); \
            }
            METRIC_LIST(X_MFG_METRIC_)
#undef X_MFG_METRIC_
            Assert::IsTrue(found);
        }
    };

    TEST_CLASS(FrameGenerationMultiplierFormatTests)
    {
    public:
        TEST_METHOD(WholeIntegerFormatsExactMultipliers)
        {
            Assert::AreEqual(std::wstring(L"1"), p2c::pmon::met::FormatWholeIntegerValue(1.0f));
            Assert::AreEqual(std::wstring(L"2"), p2c::pmon::met::FormatWholeIntegerValue(2.0f));
            Assert::AreEqual(std::wstring(L"4"), p2c::pmon::met::FormatWholeIntegerValue(4.0f));
        }

        TEST_METHOD(WholeIntegerRoundsFractionalMultipliers)
        {
            Assert::AreEqual(std::wstring(L"3"), p2c::pmon::met::FormatWholeIntegerValue(2.6f));
            Assert::AreEqual(std::wstring(L"3"), p2c::pmon::met::FormatWholeIntegerValue(2.5f));
        }
    };
}

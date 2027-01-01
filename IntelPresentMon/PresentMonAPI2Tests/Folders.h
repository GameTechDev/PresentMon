#pragma once

#include <string>
#include "../CommonUtilities/test/TestArtifacts.h"

namespace MultiClientTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "MultiClient");
}

namespace EtlLoggerTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "EtlLogger");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "EtlLogger");
}

namespace EtlTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "EtlTests");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "EtlTests");
}

namespace PacedPolling
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "PacedPolling");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "PacedPolling");
}

namespace PacedFrame
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "PacedFrame");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "PacedFrame");
}

namespace InterimBroadcasterTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "InterimBroadcaster");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "InterimBroadcaster");
}

namespace IpcComponentTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "IpcComponent");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "IpcComponent");
}

namespace IpcMcIntegrationTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "IpcMcIntegration");
}

namespace RealtimeMetricTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "RealtimeMetric");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "RealtimeMetric");
}

namespace LoggingTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "LoggingTests");
}

namespace UiLaunchTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "UiLaunch");
}

namespace CaptureCliWaitTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "CaptureCliWait");
}

namespace CaptureCliLifecycleTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "CaptureCliLifecycle");
	static const std::string outFolder_ = pmon::test::artifacts::GetCaseFolder("TestOutput", "CaptureCliLifecycle");
}

namespace MockTelemetryTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "MockTelemetry");
}

namespace PipeAcceptReliabilityTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "PipeAcceptReliability");
}

namespace PipeSecurityRegressionTests
{
	static const std::string logFolder_ = pmon::test::artifacts::GetCaseFolder("TestLogs", "PipeSecurityRegression");
}

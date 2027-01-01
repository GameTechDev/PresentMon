#include "../CommonUtilities/win/WinAPI.h"
#include "CppUnitTest.h"
#include <filesystem>
#include <fstream>
#include "Folders.h"
#include "../CommonUtilities/test/MachineExpectations.h"
#include "../PresentMonAPI2Loader/Loader.h"
#include "../PresentMonAPI2/Internal.h"
#include "../CommonUtilities/test/CrtDiagnosticsRedirect.h"
#include "TestDiagnosticsRedirect.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
namespace fs = std::filesystem;

void EnsureExists(const fs::path& path)
{
	// Create without wiping. Machine expectation measurements accumulate across the
	// whole suite via std::ios::app, but module initialize runs once per load of this
	// DLL. CTest registers every test method as its own vstest.console process, so
	// wiping here would discard the previous test's measurements and leave at most one
	// test case recorded. A fresh CTest run ID gives each invocation a new measurement file.
	try {
		fs::create_directories(path);
	}
	catch (const std::exception& ex) {
		Logger::WriteMessage(std::format("Failed to create folder [{}]: {}\n", path.string(), ex.what()).c_str());
		throw; // let MSTest see this as a test infrastructure error
	}
}

TEST_MODULE_INITIALIZE(Api2TestModuleInit)
{
	pmon::test::InstallTestDiagnosticsRedirect();
	if (pmon::util::test::IsCrtAssertRedirectEnabled()) {
		try {
			std::error_code ec;
			fs::create_directories(pmon::test::agentDiagnosticsFolder_, ec);
		}
		catch (...) {
		}
	}
	pmLoaderSetPathToMiddlewareDll_("./PresentMonAPI2.dll");
	pmSetupODSLogging_(PM_DIAGNOSTIC_LEVEL_DEBUG, PM_DIAGNOSTIC_LEVEL_ERROR, false);
	pmon::test::ReapplyTestDiagnosticsRedirectIfEnabled();
	// setup folders
	// Each CTest method runs in its own test host. The run ID groups all
	// artifacts from one CI attempt, while the case ID keeps methods and their
	// child-process output separate. Never delete another case's diagnostics.
	EnsureExists(pmon::test::artifacts::RunDirectory());
	EnsureExists(pmon::test::artifacts::CaseDirectory());
	try {
		std::ofstream caseInfo{ fs::path{ pmon::test::artifacts::CaseDirectory() } / "case.txt", std::ios::trunc };
		caseInfo << "run_id=" << pmon::test::artifacts::RunId() << "\n";
		caseInfo << "case_id=" << pmon::test::artifacts::CaseId() << "\n";
	}
	catch (...) {
		Logger::WriteMessage("Failed to write test case metadata\n");
	}
	EnsureExists(MultiClientTests::logFolder_);
	EnsureExists(EtlLoggerTests::logFolder_);
	EnsureExists(EtlLoggerTests::outFolder_);
	EnsureExists(EtlTests::logFolder_);
	EnsureExists(EtlTests::outFolder_);
	EnsureExists(PacedPolling::logFolder_);
	EnsureExists(PacedPolling::outFolder_);
	EnsureExists(PacedFrame::logFolder_);
	EnsureExists(PacedFrame::outFolder_);
	EnsureExists(IpcComponentTests::logFolder_);
	EnsureExists(IpcComponentTests::outFolder_);
	EnsureExists(UiLaunchTests::logFolder_);
	EnsureExists(CaptureCliWaitTests::logFolder_);
	EnsureExists(CaptureCliLifecycleTests::logFolder_);
	EnsureExists(CaptureCliLifecycleTests::outFolder_);
	EnsureExists(InterimBroadcasterTests::logFolder_);
	EnsureExists(InterimBroadcasterTests::outFolder_);
	EnsureExists(IpcMcIntegrationTests::logFolder_);
	EnsureExists(pmon::util::test::MachineExpectationOutputFolder);
	EnsureExists(RealtimeMetricTests::logFolder_);
	EnsureExists(RealtimeMetricTests::outFolder_);
	EnsureExists(LoggingTests::logFolder_);
	EnsureExists(MockTelemetryTests::logFolder_);
	EnsureExists(PipeAcceptReliabilityTests::logFolder_);
	EnsureExists(PipeSecurityRegressionTests::logFolder_);
}

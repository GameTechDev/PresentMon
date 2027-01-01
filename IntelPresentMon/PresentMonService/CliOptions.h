#pragma once
#include "../CommonUtilities/cli/CliFramework.h"
#include "../CommonUtilities/log/Level.h"
#include "../CommonUtilities/log/Verbose.h"
#include "GlobalIdentifiers.h"

namespace clio
{
	using namespace pmon::util::cli;
	using namespace pmon::util::log;
	struct Options : public OptionsBase<Options>
	{
	private:
		CLI::CheckedTransformer logLevelTf_{ GetLevelMapNarrow(), CLI::ignore_case };
		CLI::CheckedTransformer logVmodTf_{ GetVerboseModuleMapNarrow(), CLI::ignore_case };

	private: Group gc_{ this, "Connection", "Control client connection" }; public:
		Option<std::string> etwSessionName{ this, "--etw-session-name", "PMService", "Name to use when creating the ETW session" };
		Option<std::string> controlPipe{ this, "--control-pipe", "", "Name of the named pipe to use for the client-service control channel" };
		Flag controlPipeAllowAuClients{ this, "--control-pipe-allow-au-clients",
			"When using --control-pipe, allow authenticated users to connect (default: creator-only CO)" };
		Option<std::string> shmNamePrefix{ this, "--shm-name-prefix", R"(Global\pm_svc_shm)", "Prefix to use when naming shared memory segments" };

	private: Group gs_{ this, "Shared Memory", "Shared memory ring sizing" }; public:
		Option<size_t> frameRingSamples{ this, "--frame-ring-samples", 1000, "Number of frame samples to retain per target" };
		Option<size_t> telemetryRingSamples{ this, "--telemetry-ring-samples", 1500, "Number of telemetry samples to retain per ring" };

	private: Group gd_{ this, "Debugging", "Aids in debugging this tool" }; public:
		Flag debug{ this, "--debug,-d", "Stall service by running in a loop after startup waiting for debugger to connect" };
		Option<long long> timedStop{ this, "--timed-stop", -1, "Signal stop event after specified number of milliseconds" };
		Option<uint32_t> recoveryFailCount{ this, "--recovery-fail-count", 0, "Failure count SCM passes when it starts the service on recovery" };

	private: Group gr_{ this, "Playback", "Playback of recorded ETL files" }; public:
		Option<std::string> etlTestFile{ this, "--etl-test-file", "", "Etl test file including necessary path", CLI::ExistingFile };
		Flag pacePlayback{ this, "--pace-playback", "Process ETL events at similar cadence to realtime processing and adjust timestamps" };

	private: Group gl_{ this, "Logging", "Control logging behavior" }; public:
		Option<std::string> logDir{ this, "--log-dir", "", "Enable logging to a file in the specified directory" };
		Flag enableStdioLog{ this, "--enable-stdio-log", "Enable logging to stderr" };
		Flag disableColorizedStdioLog{ this, "--disable-colorized-stdio-log", "Disable colorized stderr logging in console mode" };
		Flag enableDebuggerLog{ this, "--enable-debugger-log", "Enable logging to system debugger" };
		Option<Level> logLevel{ this, "--log-level", Level::Error, "Severity to log at", logLevelTf_ };
		Flag logNamePid{ this, "--log-name-pid", "Append PID to log files instead of timestamp" };
		Option<std::vector<V>> logVerboseModules{ this, "--log-verbose-modules", {}, "Verbose logging modules to enable", logVmodTf_ };

	private: Group gt_{ this, "Testing", "Automated testing features" }; public:
		Flag enableTestControl{ this, "--enable-test-control", "Enable test control over stdio" };
		Flag enableMockTelemetry{ this, "--enable-mock-telemetry", "Register mock telemetry GPU/system devices with synthetic sine-wave metrics" };
		Flag mockTelemetryWithoutIdentity{ this, "--mock-telemetry-without-identity", "Mock telemetry GPU reports no LUID or PCI bus, so the telemetry coordinator is never released (requires --enable-mock-telemetry)" };

		// Service startup options can be supplied in both the executable ImagePath
		// and StartService(). The latter must win without changing CLI behavior for
		// other applications that use the shared options framework.
		TakeLast takeLast_{ etwSessionName, controlPipe, controlPipeAllowAuClients,
			shmNamePrefix, frameRingSamples, telemetryRingSamples, debug, timedStop,
			recoveryFailCount, etlTestFile, pacePlayback, logDir, enableStdioLog,
			disableColorizedStdioLog, enableDebuggerLog, logLevel, logNamePid,
			logVerboseModules, enableTestControl, enableMockTelemetry,
			mockTelemetryWithoutIdentity };

		static constexpr const char* description = "Intel PresentMon service for frame and system performance measurement";
		static constexpr const char* name = "PresentMonService.exe";
	};
}

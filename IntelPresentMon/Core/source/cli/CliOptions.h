#pragma once
#include <CommonUtilities/cli/CliFramework.h>
#include <CommonUtilities/log/Level.h>
#include <CommonUtilities/log/Verbose.h>
#include <format>
#include <map>

namespace p2c::cli
{
	using namespace ::pmon::util;
	using namespace ::pmon::util::cli;
	enum class DuplicateUiResponse
	{
		Ask,
		Yes,
		No,
	};

	inline std::map<std::string, DuplicateUiResponse> GetDuplicateUiResponseMap()
	{
		return {
			{ "ask", DuplicateUiResponse::Ask },
			{ "yes", DuplicateUiResponse::Yes },
			{ "no", DuplicateUiResponse::No },
		};
	}

	struct Options : public OptionsBase<Options>
	{
	private:
		CLI::CheckedTransformer logLevelTf_{ log::GetLevelMapNarrow(), CLI::ignore_case };
		CLI::CheckedTransformer logVmodTf_{ log::GetVerboseModuleMapNarrow(), CLI::ignore_case };
		CLI::CheckedTransformer duplicateUiResponseTf_{ GetDuplicateUiResponseMap(), CLI::ignore_case };

	private: Group gs_{ this, "Standard", "Useful to end users in production"}; public:
		Flag allowTearing{ this, "--allow-tearing", "Allow tearing presents for overlay (optional, might affect VRR)" };
		Flag disableAlpha{ this, "--disable-alpha", "Disable alpha blend composition of overlay" };
		Flag enableTimestampColumn{ this, "--enable-timestamp-column", "Enable timestamp column in capture CSV" };

	private: Group gd_{ this, "Debugging", "Aids in debugging this tool" }; public:
		Option<std::string> controlPipe{ this, "--control-pipe", R"(\\.\pipe\pm-ctrl)", "Named pipe to connect to the service with" };
		Option<std::string> shmNamePrefix{ this, "--shm-name-prefix", "pm-child-shm", "Shared memory to connect to the service with" };
		Option<std::string> etwSessionName{ this, "--etw-session-name", "pm-child-etw-session", "ETW session name when lauching service as child" };
		Flag svcAsChild{ this, "--svc-as-child", "Launch service as child console app" };
		Option<std::vector<std::pair<std::string, std::string>>> svcOptions{ this, "--svc-option", {}, "Parameterized options to pass to child service (omit -- prefix)" };
		Option<std::vector<std::string>> svcFlags{ this, "--svc-flag", {}, "Flag options to pass to child service (omit -- prefix)" };
		Flag traceExceptions{ this, "--trace-exceptions", "Add stack trace to all thrown exceptions (including SEH exceptions)" };
		Flag enableDiagnostic{ this, "--enable-diagnostic", "Enable diagnostics output (debugger only) and disable normal debugger log output" };
		Flag filesWorking{ this, "--files-working", "Use the working directory for file storage" };
		Flag waitForDebugger{ this, "--wait-for-debugger", "On entry wait for debugger to be attached, then break" };

	private: Group gl_{ this, "Logging", "Customize logging for this tool"}; public:
		Option<log::Level> logLevel{ this, "--log-level", log::Level::Error, "Severity to log at", logLevelTf_ };
		Option<log::Level> logTraceLevel{ this, "--log-trace-level", log::Level::Error, "Severity to print stacktrace at", logLevelTf_ };
		Option<std::string> logDenyList{ this, "--log-deny-list", "", "Path to log deny list (with trace overrides)", CLI::ExistingFile };
		Option<std::string> logAllowList{ this, "--log-allow-list", "", "Path to log allow list (with trace overrides)", CLI::ExistingFile };
		Option<std::string> logFolder{ this, "--log-folder", "", "Path to directory in which to store log files", CLI::ExistingDirectory };
		Flag logMiddlewareCopy{ this, "--log-middleware-copy", "Copy log entries from middleware channel to this client" };
		Flag logSynchronous{ this, "--log-synchronous", "Enable synchronous logging (submit waits for processing and flush)" };
		Option<std::vector<log::V>> logVerboseModules{ this, "--log-verbose-modules", {}, "Verbose logging modules to enable", logVmodTf_ };

	private: Group gu_{ this, "CEF UI", "Options to pass thru to the CEF UI system" }; public:
		Option<std::vector<std::pair<std::string, std::string>>> uiOptions{ this, "--ui-option", {}, "Parameterized options to pass to UI process (omit --p2c- prefix)" };
		Option<std::vector<std::string>> uiFlags{ this, "--ui-flag", {}, "Parameterized options to pass to UI process (omit --p2c- prefix)" };
		Option<std::string> uiMutexName{ this, "--ui-mutex-name", "UiBrowserProcess", "Suffix for the UI browser process mutex name" };
		Option<DuplicateUiResponse> duplicateUiResponse{ this, "--duplicate-ui-response", DuplicateUiResponse::Ask,
			"Automatic response for duplicate UI prompt: ask, yes, or no", duplicateUiResponseTf_ };

	private: Group gi_{ this, "Internal", "Internal options, do not supply manually"}; public:
		Option<std::string> middlewareDllPath{ this, "--middleware-dll-path", "", "Override middleware DLL path discovery with custom path" };

	Subcommand subcCapture{ this, "capture", "Perform headless capture of frame event data to .csv" }; public:
	private: Group gcaps_{ this, "Standard", "Standard options for the capture subcommand" }; public:
		static constexpr double waitForTargetIndefinitely = -1.;
		Option<uint32_t> capTargetPid{ this, "--target-pid", {}, "PID of the process to track" };
		Option<std::string> capTargetName{ this, "--target-name", {}, "Main module name of the process to track" };
		Option<double> capWaitForTarget{ this, "--wait-for-target", waitForTargetIndefinitely,
			"Wait for --target-name to appear; optional timeout in seconds (omit value to wait indefinitely)",
			[](CLI::Option* pOption) {
				pOption->type_size(0, 1);
				pOption->default_str("-1");
			} };
		Option<double> capDuration{ this, "--duration", 10., "How long to capture for in seconds" };
		Option<uint32_t> capTelemetryPeriod{ this, "--telemetry-period", 100, "Time between GPU/CPU telemetry samples in ms" };
		Option<uint32_t> capDefaultAdapterId{ this, "--default-adapter", {}, "Default GPU adapter id used when no device id is specified in --metrics" };
		Option<std::string> capOutput{ this, "--output", {},
			"Name of the output CSV file, optionally with absolute or relative path; defaults to a timestamped file in the working directory" };
		Option<std::vector<std::string>> capMetrics{ this, "--metrics", {}, "List of metrics to capture as columns in the output CSV file. Format: PM_METRIC_XXX[INDEX]:DEVICEID (index and device id optional)." };

	Subcommand subcList{ this, "list", "List entities for use with PresentMon SDK/headless CLI" }; public:
	private: Group glists_{ this, "Standard", "Standard options for the list subcommand" }; public:
		Flag listMetrics{ this, "--metrics,-m", "Output a list of available metrics" };
		Flag listMetricsStats{ this, "--stats,-s", "Output a list of available stats for each metric" };
		Flag listDevices{ this, "--devices,-d", "Output a list of available devices" };
		Flag listFilterFrame{ this, "--filter-frame,-f", "Filter to only metrics available for use with frame event capture" };
		Flag listFilterDynamic{ this, "--filter-dynamic,-y", "Filter to only metrics available for use with dynamic polling" };
		Option<std::string> listSearch{ this, "--search", {}, "Substring to filter metric results on (case-insensitive)" };

	Subcommand subcDumpCaps{ this, "dump-caps", "Dump frame-query metric availability matrix to CSV" }; public:
	private: Group gdumpcaps_{ this, "Standard", "Standard options for the dump-caps subcommand" }; public:
		Option<std::string> dumpCapsOutput{ this, "--output", {}, "Path of the output CSV file" };

	Subcommand subcShow{ this, "show", "Show static CLI diagnostic information" }; public:
	private: Group gshows_{ this, "Standard", "Standard options for the show subcommand" }; public:
		Flag showLogFolder{ this, "--log-folder", "Open the default appdata log folder in Explorer" };
		Flag showVerboseModules{ this, "--verbose-modules", "List names of all verbose modules" };
		Option<std::vector<std::string>> showVerboseBitset{ this, "--verbose-bitset", {}, "Compute ORed module-bitset hex value for given module names", [](CLI::Option* pOption) {
			pOption->expected(1, -1);
		} };
	

		static constexpr const char* description = "PresentMon performance overlay and trace capture application";
		static constexpr const char* name = "PresentMon.exe";

	private:
		MutualExclusion exclCapTgt_{ capTargetPid, capTargetName };
		MutualExclusion exclListFilter_{ listFilterFrame, listFilterDynamic };
		MutualExclusion exclLogList_{ logDenyList, logAllowList };
		Dependency inclCapWait_{ capWaitForTarget, capTargetName };
		Dependency inclSvcSes_{ etwSessionName, svcAsChild };
		Dependency inclSvcOpt_{ svcOptions, svcAsChild };
		Dependency inclSvcFlg_{ svcFlags, svcAsChild };
		Dependency inclListFrame_{ listFilterFrame, listMetrics };
		Dependency inclListDyna_{ listFilterDynamic, listMetrics };
		Dependency inclListSearch_{ listSearch, listMetrics };
		Dependency inclListMetricsStats_{ listMetricsStats, listMetrics };
	};
}

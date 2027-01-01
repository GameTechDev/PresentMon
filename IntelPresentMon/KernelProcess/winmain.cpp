#include "../CommonUtilities/win/WinAPI.h"
#include "../Core/source/kernel/Kernel.h"
#include "../Core/source/infra/util/FolderResolver.h"
#include "../CommonUtilities/log/IdentificationTable.h"
#include "../Interprocess/source/act/SymmetricActionServer.h"
#include "kact/KernelExecutionContext.h"
#include "../AppCef/source/util/cact/TargetLostAction.h"
#include "../AppCef/source/util/cact/OverlayDiedAction.h"
#include "../AppCef/source/util/cact/PresentmonInitFailedAction.h"
#include "../AppCef/source/util/cact/StalePidAction.h"
#include "../AppCef/source/util/cact/HotkeyFiredAction.h"
#include "../AppCef/source/util/UiProcessGuard.h"
#include "../AppCef/source/util/CliOptions.h"
#include "../PresentMonAPIWrapper/PresentMonAPIWrapper.h"
#include "../PresentMonAPIWrapper/StaticQuery.h"
#include "../Interprocess/source/SystemDeviceId.h"
#include "../PresentMonAPIWrapperCommon/EnumMap.h"
#include <Core/source/cli/CliOptions.h>
#include <PresentMonAPI2Loader/Loader.h>
#include <Core/source/infra/LogSetup.h>
#include <Core/source/infra/LoggingConfigurationStore.h>
#include <CommonUtilities/log/Verbose.h>
#include <Core/source/pmon/FrameMetricCapabilitiesCsv.h>
#include <CommonUtilities/file/PathUtils.h>
#include <CommonUtilities/win/Utilities.h>
#include <CommonUtilities/win/Privileges.h>
#include <CommonUtilities/win/ProcessMapBuilder.h>
#include <Versioning/BuildId.h>
#include <Shobjidl.h>
#include <boost/process/v2/process.hpp>
#include <boost/process/v2/windows/as_user_launcher.hpp>
#include <ranges>
#include <iostream>
#include <memory>
#include <mutex>
#include <atomic>
#include <exception>
#include <filesystem>

using namespace pmon;
namespace vi = std::views;
namespace rn = std::ranges;
using namespace std::literals;
namespace bp2 = boost::process::v2;
namespace as = boost::asio;

namespace kproc
{
	using KernelServer = ipc::act::SymmetricActionServer<kact::KernelExecutionContext, ipc::act::PairedSinglePeerServerPolicy>;

	namespace cact = p2c::client::util::cact;

	class KernelHandler : public p2c::kern::KernelHandler
	{
	public:
		KernelHandler(KernelServer& server) : server_{ &server } {}
		void Detach()
		{
			std::lock_guard lk{ mtx_ };
			server_ = nullptr;
		}
		void OnTargetLost(uint32_t pid) override
		{
			Send_(cact::TargetLostAction::Params{ pid });
		}
		void OnOverlayDied() override
		{
			Send_(cact::OverlayDiedAction::Params{});
		}
		void OnPresentmonInitFailed() override
		{
			Send_(cact::PresentmonInitFailedAction::Params{});
		}
		void OnStalePidSelected() override
		{
			Send_(cact::StalePidAction::Params{});
		}
	private:
		template<class Params>
		void Send_(Params&& params)
		{
			std::lock_guard lk{ mtx_ };
			if (server_) {
				server_->DispatchDetached(std::forward<Params>(params));
			}
		}
		std::mutex mtx_;
		KernelServer* server_ = nullptr;
	};
	class HeadlessKernelHandler : public p2c::kern::KernelHandler
	{
	public:
		enum class StopReason : int
		{
			None = 0,
			TargetExited,
			OverlayDied,
			PresentmonInitFailed,
			StalePidSelected,
		};

		void OnTargetLost(uint32_t pid) override
		{
			SetStopReason_(StopReason::TargetExited);
			stopEvent_.Set();
		}
		void OnOverlayDied() override
		{
			SetStopReason_(StopReason::OverlayDied);
			stopEvent_.Set();
		}
		void OnPresentmonInitFailed() override
		{
			SetStopReason_(StopReason::PresentmonInitFailed);
			stopEvent_.Set();
		}
		void OnStalePidSelected() override
		{
			SetStopReason_(StopReason::StalePidSelected);
			stopEvent_.Set();
		}
		StopReason GetStopReason() const
		{
			return stopReason_.load();
		}
		// data
		::pmon::util::win::Event stopEvent_;
	private:
		void SetStopReason_(StopReason reason)
		{
			auto expected = StopReason::None;
			stopReason_.compare_exchange_strong(expected, reason);
		}
		std::atomic<StopReason> stopReason_{ StopReason::None };
	};

	bool IsRedirectedStdHandle_(DWORD stdHandle)
	{
		const auto type = GetFileType(GetStdHandle(stdHandle));
		return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
	}

	namespace
	{
		enum class CaptureUserStopReason : int
		{
			None = 0,
			QuitCommand,
			CtrlC,
			CtrlBreak,
			ConsoleClose,
		};

		struct CaptureUserStopState
		{
			void Reset()
			{
				reason.store(CaptureUserStopReason::None);
				event.Reset();
				teardownDone.Reset();
			}
			void Signal(CaptureUserStopReason stopReason)
			{
				auto expected = CaptureUserStopReason::None;
				if (reason.compare_exchange_strong(expected, stopReason)) {
					event.Set();
				}
			}

			util::win::Event event;
			// signalled once capture teardown has finished, so a console close handler can wait on it
			util::win::Event teardownDone;
			std::atomic<CaptureUserStopReason> reason{ CaptureUserStopReason::None };
		};

		CaptureUserStopState& CaptureUserStopState_()
		{
			// Process lifetime prevents a console handler already in flight from
			// observing destroyed state during capture teardown.
			static CaptureUserStopState state;
			return state;
		}

		// Upper bound on holding the process open after a console close. Windows gives close
		// handlers only a few seconds before it terminates the process, so stay well inside that.
		constexpr auto kConsoleCloseTeardownTimeout = 4s;

		BOOL WINAPI CaptureConsoleCtrlHandler_(DWORD signal)
		{
			if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT || signal == CTRL_CLOSE_EVENT) {
				const auto reason = signal == CTRL_C_EVENT
					? CaptureUserStopReason::CtrlC
					: signal == CTRL_BREAK_EVENT
					? CaptureUserStopReason::CtrlBreak
					: CaptureUserStopReason::ConsoleClose;
				CaptureUserStopState_().Signal(reason);
				if (signal == CTRL_CLOSE_EVENT) {
					// The OS ends the process as soon as this handler returns, so hold it open
					// until capture teardown has actually finished (bounded by the close timeout).
					util::win::WaitAnyEventFor(kConsoleCloseTeardownTimeout, CaptureUserStopState_().teardownDone);
				}
				return TRUE;
			}
			return FALSE;
		}

		class ScopedCaptureConsoleCtrlHandler
		{
		public:
			ScopedCaptureConsoleCtrlHandler()
			{
				CaptureUserStopState_().Reset();
				SetConsoleCtrlHandler(CaptureConsoleCtrlHandler_, TRUE);
			}
			~ScopedCaptureConsoleCtrlHandler()
			{
				// declared before the kernel and the other capture objects in WinMain, so they are
				// already torn down (capture file finalized) by the time this runs
				CaptureUserStopState_().teardownDone.Set();
				SetConsoleCtrlHandler(CaptureConsoleCtrlHandler_, FALSE);
			}
			ScopedCaptureConsoleCtrlHandler(const ScopedCaptureConsoleCtrlHandler&) = delete;
			ScopedCaptureConsoleCtrlHandler& operator=(const ScopedCaptureConsoleCtrlHandler&) = delete;
		};
	}

	bool TryAttachToParentConsole_()
	{
		const bool stdinRedirected = IsRedirectedStdHandle_(STD_INPUT_HANDLE);
		const bool stdoutRedirected = IsRedirectedStdHandle_(STD_OUTPUT_HANDLE);
		const bool stderrRedirected = IsRedirectedStdHandle_(STD_ERROR_HANDLE);
		if (AttachConsole(ATTACH_PARENT_PROCESS)) {
			// Only bind standard streams that were not redirected by the parent.
			// Reopening a pipe or file as CONOUT$ breaks shell pipelines and capture.
			FILE* f;
			if (!stdoutRedirected) {
				freopen_s(&f, "CONOUT$", "w", stdout);
			}
			if (!stderrRedirected) {
				freopen_s(&f, "CONOUT$", "w", stderr);
			}
			// Preserve redirected stdin for automation commands such as %q.
			if (!stdinRedirected) {
				freopen_s(&f, "CONIN$", "r", stdin);
			}
			return true;
		}
		return false;
	}

	void AllocAndBindConsole_()
	{
		AllocConsole();
		FILE* f;
		freopen_s(&f, "CONOUT$", "w", stdout);
		freopen_s(&f, "CONOUT$", "w", stderr);
		freopen_s(&f, "CONIN$", "r", stdin);
	}

	enum class ConcurrentUiInstanceAction
	{
		BringToForeground,
		KillPrevious,
	};

	ConcurrentUiInstanceAction ShowConcurrentUiInstanceDialog_()
	{
		const auto result = MessageBoxW(nullptr,
			L"Intel PresentMon is already running; concurrent instances are not supported. "
			L"Bring previous instance to the foreground?\n\n"
			L"Select Yes to bring previous instance to the foreground.\n"
			L"Select No to terminate it and launch a new one.",
			L"Intel PresentMon",
			MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING | MB_APPLMODAL | MB_SETFOREGROUND);
		return result == IDYES ?
			ConcurrentUiInstanceAction::BringToForeground :
			ConcurrentUiInstanceAction::KillPrevious;
	}

	ConcurrentUiInstanceAction MakeConcurrentUiInstanceAction_(p2c::cli::DuplicateUiResponse response)
	{
		switch (response) {
		case p2c::cli::DuplicateUiResponse::Yes:
			return ConcurrentUiInstanceAction::BringToForeground;
		case p2c::cli::DuplicateUiResponse::No:
			return ConcurrentUiInstanceAction::KillPrevious;
		default:
			return ShowConcurrentUiInstanceDialog_();
		}
	}

	int HandleConcurrentUiInstance_(std::string_view uiMutexName, p2c::cli::DuplicateUiResponse response)
	{
		if (MakeConcurrentUiInstanceAction_(response) == ConcurrentUiInstanceAction::KillPrevious) {
			if (p2c::client::util::TerminateUiInstanceProcessTree(uiMutexName)) {
				return 0;
			}
			if (response == p2c::cli::DuplicateUiResponse::No) {
				pmlog_warn("Unable to close the previous Intel PresentMon instance");
				return p2c::client::util::UiAlreadyRunningExitCode;
			}
			MessageBoxW(nullptr,
				L"Unable to close the previous Intel PresentMon instance.",
				L"Intel PresentMon",
				MB_ICONERROR | MB_APPLMODAL | MB_SETFOREGROUND);
			return p2c::client::util::UiAlreadyRunningExitCode;
		}

		p2c::client::util::BringUiBrowserWindowToFront(uiMutexName);
		return p2c::client::util::UiAlreadyRunningExitCode;
	}

	class KillOnCloseJob
	{
	public:
		KillOnCloseJob(HANDLE hProcess)
			:
			hJob_{ CreateJobObjectW(nullptr, nullptr) }
		{
			if (!hJob_) {
				pmlog_warn("failed to create UI process job object").hr();
				return;
			}

			JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
			limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			if (!SetInformationJobObject(
				hJob_.Get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
				pmlog_warn("failed to configure UI process job object").hr();
				hJob_.Clear();
				return;
			}

			if (!AssignProcessToJobObject(hJob_.Get(), hProcess)) {
				pmlog_warn("failed to attach UI process to job object").hr();
				hJob_.Clear();
			}
		}

	private:
		::pmon::util::win::Handle hJob_;
	};

#ifndef NDEBUG
	BOOL CALLBACK LogOutputMonitorCoordinatesCallback_(HMONITOR, HDC, LPRECT pMonitorRect, LPARAM pUserData)
	{
		auto& outputIndex = *reinterpret_cast<int*>(pUserData);
		const auto width = pMonitorRect->right - pMonitorRect->left;
		const auto height = pMonitorRect->bottom - pMonitorRect->top;

		pmlog_dbg(std::format("Output monitor [{}] window space: left={} right={} top={} bottom={} width={} height={}",
			outputIndex,
			pMonitorRect->left,
			pMonitorRect->right,
			pMonitorRect->top,
			pMonitorRect->bottom,
			width,
			height));
		++outputIndex;
		return TRUE;
	}

	void LogOutputMonitorCoordinates_()
	{
		int outputIndex = 0;
		if (!EnumDisplayMonitors(nullptr, nullptr, LogOutputMonitorCoordinatesCallback_, reinterpret_cast<LPARAM>(&outputIndex))) {
			pmlog_warn("failed to enumerate output monitors").hr();
		}
		else if (outputIndex == 0) {
			pmlog_warn("no output monitors enumerated");
		}
	}
#endif
}

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
	using namespace kproc;
	using namespace p2c;

#ifdef NDEBUG
	constexpr bool is_debug = false;
#else
	constexpr bool is_debug = true;
#endif

	try {
		util::log::IdentificationTable::AddThisProcess("kproc");
		util::log::IdentificationTable::AddThisThread("main");
		// if we were run from a parent with a console (terminal?), try to attach there
		const bool fromTerminal = TryAttachToParentConsole_();
		// Redirected output identifies automation and test launches that have no console.
		// Report parse errors through the redirected stream so a modal dialog cannot block them.
		const bool outputRedirected = IsRedirectedStdHandle_(STD_OUTPUT_HANDLE) ||
			IsRedirectedStdHandle_(STD_ERROR_HANDLE);
		// parse the command line arguments and make them globally available
		if (auto err = cli::Options::Init(__argc, __argv, true)) {
			if (*err == 0) {
				// we don't have a console connection by default, so get one
				if (!fromTerminal) {
					AllocAndBindConsole_();
				}
				std::cout << cli::Options::GetDiagnostics() << std::endl;
				// if we're not run from terminal, make sure created console does not close immediately
				if (!fromTerminal) {
					std::cout << "Press <ENTER> to continue...";
					std::cin.get();
				}
			}
			else {
				if (fromTerminal || outputRedirected) {
					std::cerr << cli::Options::GetDiagnostics() << std::endl;
				}
				else {
					MessageBoxA(nullptr, cli::Options::GetDiagnostics().c_str(), "Command Line Parse Error",
						MB_ICONERROR | MB_APPLMODAL | MB_SETFOREGROUND);
				}
			}
			return *err;
		}
		const auto& opt = cli::Options::Get();
		if (opt.logFolder) {
			infra::util::FolderResolver::SetLogPathOverride(util::str::ToWide(*opt.logFolder));
		}
		std::optional<DWORD> captureTargetPid;
		std::optional<ScopedCaptureConsoleCtrlHandler> consoleCtrlScope;
		// do some post validation here
		if (opt.subcCapture.Active()) {
			// make sure target is specified
			if (!opt.capTargetName && !opt.capTargetPid) {
				std::cerr << "Must specify one of --target-name or --target-pid for capture" << std::endl;
				return -1;
			}
			if (opt.capWaitForTarget && *opt.capWaitForTarget != cli::Options::waitForTargetIndefinitely &&
				*opt.capWaitForTarget <= 0.) {
				std::cerr << "--wait-for-target timeout must be positive" << std::endl;
				return -1;
			}
		}
		if (opt.subcList.Active()) {
			// make sure target is specified
			if (!opt.listMetrics && !opt.listDevices) {
				std::cerr << "Must specify one of --metrics or --devices for list" << std::endl;
				return -1;
			}
		}
		if (opt.subcDumpCaps.Active()) {
			if (!opt.dumpCapsOutput) {
				std::cerr << "Must specify --output for dump-caps" << std::endl;
				return -1;
			}
		}
		if (opt.subcShow.Active()) {
			if (!opt.showVerboseModules && !opt.showVerboseBitset && !opt.showLogFolder) {
				std::cerr << "Must specify one of --log-folder, --verbose-modules, or --verbose-bitset for show" << std::endl;
				return -1;
			}
			if (opt.showLogFolder) {
				const auto logPath = infra::util::FolderResolver::Get().ResolveLogPath();
				std::error_code ec;
				std::filesystem::create_directories(logPath, ec);
				if (ec) {
					std::cerr << "Failed to create log folder: " << logPath << std::endl;
					return -1;
				}
				util::win::ExplorePath(logPath);
			}
			if (opt.showVerboseModules) {
				for (int i = 0; i < int(util::log::V::Count); i++) {
					std::cout << util::log::GetVerboseModuleName(util::log::V(i)) << "\n";
				}
			}
			if (opt.showVerboseBitset) {
				const auto verboseModuleMap = util::log::GetVerboseModuleMapNarrow();
				uint64_t verboseBitset = 0;
				for (const auto& moduleNameRaw : *opt.showVerboseBitset) {
					const auto moduleName = util::str::ToLower(moduleNameRaw);
					const auto it = verboseModuleMap.find(moduleName);
					if (it == verboseModuleMap.end() || it->second == util::log::V::Count) {
						std::cerr << std::format("Unknown verbose module '{}'", moduleNameRaw) << std::endl;
						return -1;
					}
					verboseBitset |= (1ull << uint64_t(it->second));
				}
				std::cout << std::format("0x{:X}", verboseBitset) << std::endl;
			}
			return 0;
		}
		// pause process to allow for attaching debugger
		if (opt.waitForDebugger) {
			while (!IsDebuggerPresent()) {
				std::this_thread::sleep_for(5ms);
			}
			DebugBreak();
		}
		// resolve files relative to output folder instead of installed/user folders during development
		if (opt.filesWorking) {
			infra::util::FolderResolver::SetDevMode();
		}
		// optionally override the middleware dll path (typically when running from IDE in dev cycle)
		if (auto path = opt.middlewareDllPath.AsOptional()) {
			pmLoaderSetPathToMiddlewareDll_(path->c_str());
		}

		// create logging system and ensure cleanup before main ext
		// Keep the generic early log active while the persisted store loads.
		LogChannelManager zLogMan_;

		// Load kproc-owned logging.json, then merge explicit CLI overrides before
		// applying normal logging configuration. Fail-open: logging must not abort startup.
		try {
			LoggingConfigurationStore::Get().InitializeFromDiskAndCli(opt);
		}
		catch (...) {
			pmlog_error(util::ReportException());
		}

		// configure the logging system (store effective + remaining CLI options)
		ConfigureLogging();

#ifndef NDEBUG
		LogOutputMonitorCoordinates_();
#endif

		// determine if we're running headless
		const bool headless = opt.subcCapture.Active() || opt.subcList.Active() || opt.subcDumpCaps.Active();

		// pipe logging into stdio when running headless
		if (headless) {
			ConfigureHeadlessLogging();
		}
		else if (p2c::client::util::IsUiBrowserProcessActive(*opt.uiMutexName)) {
			pmlog_warn("UI browser process already active; handling duplicate UI launch action");
			if (const auto duplicateResult = HandleConcurrentUiInstance_(*opt.uiMutexName, *opt.duplicateUiResponse)) {
				return duplicateResult;
			}
		}

		// Resolve capture target before service/kernel so --wait-for-target can arm without
		// StartTracking retries. Logging is already configured so failures stay in the log.
		if (opt.subcCapture.Active()) {
			// Start listening before target discovery so an armed --wait-for-target
			// capture can be cancelled with the same %q command as an active capture.
			consoleCtrlScope.emplace();
			std::thread{ [] {
				std::ios::sync_with_stdio(false);
				for (std::string line; std::getline(std::cin, line);) {
					const auto trimmed = util::str::TrimWhitespace(line);
					if (trimmed == "%q") {
						CaptureUserStopState_().Signal(CaptureUserStopReason::QuitCommand);
						break;
					}
				}
			} }.detach();
			if (opt.capTargetPid) {
				try {
					util::win::OpenProcess(*opt.capTargetPid);
					captureTargetPid = *opt.capTargetPid;
				}
				catch (...) {
					pmlog_error("Failed to find any process with specified pid")
						.pmwatch(*opt.capTargetPid).no_trace();
					return -1;
				}
			}
			else if (opt.capTargetName) {
				const auto target = util::str::ToWide(util::str::ToLower(*opt.capTargetName));
				auto ResolveTargetPid_ = [&]() -> std::optional<DWORD> {
					const auto procs = util::win::ProcessMapBuilder{}.AsNameMap(true);
					const auto it = procs.find(target);
					if (it != procs.end()) {
						return it->second.pid;
					}
					return std::nullopt;
				};
				if (auto found = ResolveTargetPid_()) {
					captureTargetPid = *found;
				}
				else if (!opt.capWaitForTarget) {
					pmlog_error("Failed to find any processes matching supplied main module name")
						.pmwatch(*opt.capTargetName).no_trace();
					return -1;
				}
				else {
					const auto timeoutSec = *opt.capWaitForTarget == cli::Options::waitForTargetIndefinitely
						? std::optional<double>{}
						: std::optional{ *opt.capWaitForTarget };
					std::cout << "Waiting for process '" << *opt.capTargetName << "'..." << std::endl;
					pmlog_info("Waiting for capture target process").pmwatch(*opt.capTargetName);
					const auto deadline = timeoutSec
						? std::optional{ std::chrono::steady_clock::now() + *timeoutSec * 1s }
						: std::nullopt;
					for (;;) {
						if (util::win::WaitAnyEventFor(50ms, CaptureUserStopState_().event)) {
							if (CaptureUserStopState_().reason.load() == CaptureUserStopReason::QuitCommand) {
								pmlog_info("Capture wait terminated by %q command");
								std::cerr << "Capture terminated by %q command." << std::endl;
							}
							else {
								pmlog_info("Capture wait terminated by console signal");
								std::cerr << "Capture stopped before target appeared." << std::endl;
							}
							return 0;
						}
						if (auto found = ResolveTargetPid_()) {
							captureTargetPid = *found;
							break;
						}
						if (deadline && std::chrono::steady_clock::now() >= *deadline) {
							pmlog_error("Timed out waiting for process matching supplied main module name")
								.pmwatch(*opt.capTargetName).no_trace();
							return -1;
						}
					}
				}
			}
		}

		// set the app id so that windows get grouped
		// TODO: verify operation when multiple app instances running concurrently
		SetCurrentProcessExplicitAppUserModelID(L"Intel.PresentMon");

		pmlog_info(std::format("== kernel process starting build#{} clean:{} ==",
			bid::BuildIdShortHash(), !bid::BuildIdDirtyFlag()));

		// launch the service as a child process if desired (typically during development)
		as::io_context ioctx;
		std::optional<bp2::basic_process<as::io_context::executor_type>> svcChild;
		if (opt.svcAsChild) {
			// compile fixed CLI options
			auto args = std::vector<std::string>{
				"--control-pipe"s, *opt.controlPipe,
				"--shm-name-prefix"s, *opt.shmNamePrefix,
				"--etw-session-name"s, *opt.etwSessionName,
				"--log-level"s, util::log::GetLevelName(util::log::GlobalPolicy::Get().GetLogLevel()),
				"--enable-stdio-log"s,
			};
			// append verbose module options from effective logging configuration
			LoggingConfigurationStore::AppendVerboseModuleArgs(args, "--log-verbose-modules",
				LoggingConfigurationStore::Get().GetEffective().verboseModules);
			for (auto& f : *opt.svcFlags) {
				args.push_back("--" + f);
			}
			for (auto& o : *opt.svcOptions) {
				args.push_back("--" + o.first);
				args.push_back(o.second);
			}
			// launch service child process
			// WORKAROUND: keep a relative exe name while forcing install-dir cwd for child startup.
			// Remove this when our Boost.Process version no longer breaks cli args for absolute exe paths.
			{
				::pmon::util::file::ScopedWorkingDirectory setInstallWorkingDirectory{
					infra::util::FolderResolver::ResolveInstallPath()
				};
				svcChild = bp2::windows::default_launcher{}(ioctx, "PresentMonService.exe"s, std::move(args));
			}
			// wait for pipe availability of service api
			if (!::pmon::util::win::WaitForNamedPipe(*opt.controlPipe, 1500000)) {
				pmlog_error("timeout waiting for child service control pipe to go online");
				return -1;
			}
		}

		//// connect to the middleware diagnostic layer (not generally used by ipm since we connect
		//// to logging directly via copy channel in dev and log middleware to file in production)
		//std::optional<pmapi::DiagnosticHandler> diag;
		//try {
		//    if (opt.enableDiagnostic && opt.cefType && *opt.cefType == "renderer") {
		//        diag.emplace(
		//            (PM_DIAGNOSTIC_LEVEL)opt.logLevel.AsOptional().value_or(log::GlobalPolicy::Get().GetLogLevel()),
		//            PM_DIAGNOSTIC_OUTPUT_FLAGS_DEBUGGER | PM_DIAGNOSTIC_OUTPUT_FLAGS_QUEUE,
		//            [](const PM_DIAGNOSTIC_MESSAGE& msg) {
		//            auto ts = msg.pTimestamp ? msg.pTimestamp : std::string{};
		//            pmlog_(log::Level(msg.level)).note(std::format("@@ D I A G @@ => <{}> {}", ts, msg.pText));
		//        }
		//        );
		//    }
		//} pmcatch_report;

		// if we are just listing, do not launch Kernel, just use API directly here and exit
		if (opt.subcList.Active()) {
			// connect to service
			auto session = [&] {
				if (svcChild || opt.controlPipe) {
					return pmapi::Session{ *opt.controlPipe };
				}
				else {
					return pmapi::Session{};
				}
			}();
			// get introspection data
			auto pIntro = session.GetIntrospectionRoot();
			// get lookup for metric type enum
			auto pMetricTypeLut = pmapi::EnumMap::GetKeyMap(PM_ENUM_METRIC_TYPE);
			// list metrics
			if (opt.listMetrics) {
				std::cout << "List of metrics:\n";
				for (auto&& m : pIntro->GetMetrics()) {
					// filtering
					auto t = m.GetType();
					if (opt.listFilterFrame) {
						if (t == PM_METRIC_TYPE_DYNAMIC) {
							continue;
						}
					}
					if (opt.listFilterDynamic) {
						if (t == PM_METRIC_TYPE_STATIC) {
							continue;
						}
					}
					auto&& s = m.Introspect();
					if (opt.listSearch) {
						auto search = [nd = util::str::ToLower(*opt.listSearch)](const std::string& hs) {
							return util::str::ToLower(hs).contains(nd);
						};
						if (!search(s.GetSymbol()) && !search(s.GetName()) && !search(s.GetDescription())) {
							continue;
						}
					}
					// output
					std::cout << s.GetSymbol() << "  [" << pMetricTypeLut->at(t).narrowName << "]:\n";
					std::cout << "   " << s.GetDescription() << "\n";
					if (opt.listMetricsStats) {
						// output list of stats for this metric if requested
						std::cout << "   Stats: { ";
						for (auto&& s : m.GetStatInfo()) {
							std::cout << s.IntrospectStat().GetSymbol() << " ";
						}
						std::cout << "}\n";
					}
					std::cout << "\n";
				}
			}
			// list adapter devices
			if (opt.listDevices) {
				std::cout << "List of queryable devices:\n";
				for (auto&& d : pIntro->GetDevices()) {
					std::cout << d.GetName() << " [" << d.GetId() << "] "
						<< d.IntrospectVendor().GetName()
						<< " (" << d.IntrospectType().GetName() << ")\n";
				}
			}
			return 0;
		}

		if (opt.subcDumpCaps.Active()) {
			try {
				auto session = [&] {
					if (svcChild || opt.controlPipe) {
						return pmapi::Session{ *opt.controlPipe };
					}
					else {
						return pmapi::Session{};
					}
				}();
				auto pIntro = session.GetIntrospectionRoot();
				std::string systemCpuName;
				try {
					systemCpuName = pmapi::PollStatic(session, PM_METRIC_CPU_NAME, ::pmon::ipc::kSystemDeviceId)
						.As<std::string>();
				}
				catch (...) {
				}
				const std::filesystem::path outputPath{
					std::u8string_view{ reinterpret_cast<const char8_t*>(opt.dumpCapsOutput->data()),
						opt.dumpCapsOutput->size() } };
				p2c::pmon::WriteFrameMetricCapabilitiesCsv(*pIntro, outputPath, systemCpuName);
			}
			catch (const std::exception& e) {
				std::cerr << std::format("dump-caps failed: {}", e.what()) << std::endl;
				return -1;
			}
			catch (...) {
				std::cerr << "dump-caps failed" << std::endl;
				return -1;
			}
			return 0;
		}

		// this pointer serves as a way to set the kernel on the server exec context after the server is created
		p2c::kern::Kernel* pKernel = nullptr;
		// active object that creates a window and sinks raw input messages to listen for hotkey presses
		p2c::win::Hotkeys hotkeys;
		// this server serves the UI. It has no listening pipe: each UI launch gets a private pipe pair
		// whose client end only that UI inherits (OpenPairedSession), so no other process can connect
		auto pServer = std::make_unique<KernelServer>(kact::KernelExecutionContext{ .ppKernel = &pKernel, .pHotkeys = &hotkeys },
			std::format("pm-kernel-ui-{}", GetCurrentProcessId()),
			util::pipe::DuplexPipe::GetPrivateControlPipeSecurityString(false), headless);
		// set the hotkey manager to send notifications via the action server
		hotkeys.SetHandler([&pServer](int action) {
			if (pServer) {
				pServer->DispatchDetached(p2c::client::util::cact::HotkeyFiredAction::Params{ .actionId = action });
			}
		});
		// select which handler to use for kernel async events/signals
		auto pKernelHandler = [&]() -> std::unique_ptr<::p2c::kern::KernelHandler> {
			if (headless) {
				// this handler receives events from the kernel and prints to cerr while signaling early exit
				return std::make_unique<HeadlessKernelHandler>();
			}
			else {
				// this handler receives events from the kernel and transmits them to the render process via the server
				return std::make_unique<KernelHandler>(*pServer);
			}
		}();
		// the kernel manages the PresentMon data collection and the overlay rendering
		p2c::kern::Kernel kernel{ pKernelHandler.get(), headless};
		// new we set this pointer, giving the server access to the Kernel
		pKernel = &kernel;
		// Destroyed first: stop hotkeys, join and destroy the server while Kernel is alive.
		struct ActionServerTeardown_
		{
			p2c::win::Hotkeys& hotkeys;
			std::unique_ptr<KernelServer>& server;
			KernelHandler* handler = nullptr;
			~ActionServerTeardown_()
			{
				hotkeys.Stop();
				if (handler) {
					handler->Detach();
				}
				if (!server) {
					return;
				}
				server->BeginShutdown();
				if (!server->WaitForShutdown()) {
					pmlog_error("Kernel action server runner did not stop while Kernel was still alive");
					std::terminate();
				}
				server.reset();
			}
		} actionServerTeardown_{ hotkeys, pServer,
			dynamic_cast<KernelHandler*>(pKernelHandler.get()) };
		// run the UI when not headless
		if (!headless) {
			uint64_t uiLaunchAttempt = 0;
			for (;;) {
				// compose optional cli args for cef process tree
				auto args = std::vector<std::string>{
					opt.filesWorking ? "--p2c-files-working"s : ""s,
				} | vi::filter(std::not_fn(&std::string::empty)) | rn::to<std::vector>();
				// Forward effective diagnostic logging settings (persisted + CLI + UI).
				args.append_range(LoggingConfigurationStore::BuildCefLaunchArgs(
					LoggingConfigurationStore::Get().GetEffective()));
				bool allOriginsAllowed = false;
				for (auto& f : *opt.uiFlags) {
					if (f == "enable-chromium-debug") {
						// needed in order to connect Chrome debuggers to CEF
						args.push_back("--remote-allow-origins=*");
						allOriginsAllowed = true;
					}
					args.push_back("--p2c-" + f);
				}
				if (kernel.InitializationFailed()) {
					const auto classification = kernel.ServiceUnavailable()
						? p2c::client::util::cli::PresentmonInitFailure::ServiceUnavailable
						: p2c::client::util::cli::PresentmonInitFailure::Generic;
					args.push_back("--p2c-presentmon-init-failed");
					args.push_back(p2c::client::util::cli::PresentmonInitFailureToken(classification));
				}
				for (auto& o : *opt.uiOptions) {
					if (o.first == "url" && is_debug && !allOriginsAllowed) {
						// needed in order to connect Chrome debuggers to CEF
						args.push_back("--remote-allow-origins=*");
					}
					args.push_back("--p2c-" + o.first);
					args.push_back(o.second);
				}
				const auto cefLogPipe = std::format("pm-ui-log-{}-{}", GetCurrentProcessId(), uiLaunchAttempt++);
				// a new pipe pair for this UI; this also ends the session of any UI launched before it
				auto uiPipe = pServer->OpenPairedSession();
				// the launcher passes on only listed handles, and each must be marked inheritable
				if (!SetHandleInformation(uiPipe, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
					pmlog_error("Failed to make the UI pipe handle inheritable").hr();
				}
				// add fixed CLI options to the args vector
				args.append_range(std::vector{
					"--p2c-ui-mutex-name"s, *opt.uiMutexName,
					"--p2c-act-handle"s, std::to_string((uintptr_t)uiPipe.Get()),
					"--p2c-log-pipe-name"s, cefLogPipe
				});
				// launch the CEF browser process, which in turn launches all the other processes in the CEF process constellation
				auto cefChild = [&] {
					// WORKAROUND: keep a relative exe name while forcing install-dir cwd for child startup.
					// Remove this when our Boost.Process version no longer breaks cli args for absolute exe paths.
					::pmon::util::file::ScopedWorkingDirectory setInstallWorkingDirectory{
						infra::util::FolderResolver::ResolveInstallPath()
					};
					// the UI inherits the pipe handle and no other handle; auto, because the launchers'
					// call operators are not virtual and must be called on the concrete type
					auto launch = [&](auto& launcher) {
						launcher.inherited_handles.push_back(uiPipe.Get());
						return launcher(ioctx, "PresentMonUI.exe"s, args);
					};
					if (util::win::WeAreElevated()) {
						// No fallback to an elevated UI: Chromium would relaunch it de-elevated,
						// and the relaunched UI does not inherit the kernel pipe, so it could never connect.
						try {
							pmlog_info("detected elevation, attempting integrity downgrade");
							auto mediumTokenPack = util::win::PrepareMediumIntegrityToken();
							bp2::windows::as_user_launcher launcher{ mediumTokenPack.hMediumToken.Get() };
							return launch(launcher);
						}
						catch (...) {
							pmlog_error(util::ReportException("Failed to launch the UI at reduced integrity"));
							MessageBoxW(nullptr,
								L"Intel PresentMon could not start its window with reduced privileges. "
								L"Start Intel PresentMon without \"Run as administrator\".",
								L"Intel PresentMon",
								MB_ICONERROR | MB_APPLMODAL | MB_SETFOREGROUND);
							throw;
						}
					}
					bp2::windows::default_launcher launcher;
					return launch(launcher);
				}();
				// The UI has its own copy now. Ours must not stay open: the session ends only when
				// every copy of the client end is closed, which is how the kernel sees the UI exit.
				uiPipe = util::win::Handle{};

				KillOnCloseJob uiJob{ cefChild.native_handle() };

				// connect logging to the CEF process constellation
				ConnectToLoggingSourcePipe(cefLogPipe);

				// don't exit this process until the CEF control panel exits
				const auto cefExitCode = cefChild.wait();
				if (cefExitCode == p2c::client::util::UiAlreadyRunningExitCode) {
					pmlog_warn("UI client reported existing browser process; handling duplicate UI launch action");
					if (const auto duplicateResult = HandleConcurrentUiInstance_(*opt.uiMutexName, *opt.duplicateUiResponse)) {
						return duplicateResult;
					}
					continue;
				}
				if (cefExitCode != 0) {
					pmlog_warn(std::format("UI client exited with code {}", cefExitCode));
					return cefExitCode;
				}
				break;
			}
		}
		// TODO: organize headless CLI code into own source modules
		else if (opt.subcCapture.Active()) {
			if (!captureTargetPid) {
				pmlog_error("Capture target was not resolved before capture start").no_trace();
				return -1;
			}
			const auto pid = *captureTargetPid;
			pmlog_info("Running headless capture").pmwatch(pid);
			auto* pHeadlessHandler = dynamic_cast<HeadlessKernelHandler*>(pKernelHandler.get());
			if (!pHeadlessHandler) {
				pmlog_error("Headless capture requires HeadlessKernelHandler").no_trace();
				return -1;
			}
			auto fullPathOverride = opt.capOutput.AsOptional().transform([](const auto& path) {
				return util::str::ToWide(path);
			});
			// Without --output, write a timestamped CSV into the process working directory.
			std::wstring capturePath;
			if (!fullPathOverride) {
				capturePath = std::filesystem::current_path().wstring();
			}
			auto pSpec = std::make_unique<kern::OverlaySpec>(kern::OverlaySpec{
				.pid = pid,
				.capturePath = std::move(capturePath),
				.captureFullPathOverride = std::move(fullPathOverride),
				.etwFlushPeriod = 20.,
				.manualEtwFlush = true,
				.telemetrySamplingPeriodMs = *opt.capTelemetryPeriod,
				.hideAlways = true,
			});
			if (opt.capDefaultAdapterId && *opt.capDefaultAdapterId > 0) {
				pSpec->frameQueryAdapterId = *opt.capDefaultAdapterId;
			}
			std::cout << "Starting capture..." << std::endl;
			kernel.PushSpec(std::move(pSpec));
			kernel.SetCapture(true);
			auto& userStopState = CaptureUserStopState_();
			const auto ReportCaptureWaitResult_ = [&](std::optional<uint32_t> signaledIndex) {
				if (!signaledIndex) {
					std::cout << "Capture complete: duration elapsed." << std::endl;
					return true;
				}
				if (*signaledIndex == 1) {
					switch (userStopState.reason.load()) {
					case CaptureUserStopReason::QuitCommand:
						std::cout << "Capture stopped by %q command." << std::endl;
						return true;
					case CaptureUserStopReason::CtrlC:
						std::cout << "Capture stopped by Ctrl+C." << std::endl;
						return true;
					case CaptureUserStopReason::CtrlBreak:
						std::cout << "Capture stopped by Ctrl+Break." << std::endl;
						return true;
					case CaptureUserStopReason::ConsoleClose:
						std::cout << "Capture stopped because the console was closed." << std::endl;
						return true;
					default:
						std::cerr << "Capture failed: unknown user stop reason." << std::endl;
						return false;
					}
				}
				switch (pHeadlessHandler->GetStopReason()) {
				case HeadlessKernelHandler::StopReason::TargetExited:
					std::cout << "Capture complete: target exited." << std::endl;
					return true;
				case HeadlessKernelHandler::StopReason::OverlayDied:
					std::cerr << "Capture failed: tracking terminated." << std::endl;
					return false;
				case HeadlessKernelHandler::StopReason::PresentmonInitFailed:
					std::cerr << "Capture failed: PresentMon initialization failed. Check PresentMon service status." << std::endl;
					return false;
				case HeadlessKernelHandler::StopReason::StalePidSelected:
					std::cerr << "Capture failed: target was not present." << std::endl;
					return false;
				default:
					std::cerr << "Capture failed: unknown kernel stop reason." << std::endl;
					return false;
				}
			};
			// Wait for duration, user stop (Ctrl+C / %q), or kernel stop (target exit / failure).
			bool captureSucceeded;
			if (opt.capDuration) {
				const auto dur = *opt.capDuration * 1s + 0.3s;
				captureSucceeded = ReportCaptureWaitResult_(util::win::WaitAnyEventFor(dur,
					pHeadlessHandler->stopEvent_, userStopState.event));
			}
			else {
				captureSucceeded = ReportCaptureWaitResult_(util::win::WaitAnyEvent(
					pHeadlessHandler->stopEvent_, userStopState.event));
			}
			kernel.SetCapture(false);
			if (!captureSucceeded) {
				return -1;
			}
		}

		pmlog_info("== kernel process exiting ==");
	}
	catch (...) {
		pmlog_error(util::ReportException());
		return -1;
	}

	return 0;
}




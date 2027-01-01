// Copyright (C) 2022 Intel Corporation
// SPDX-License-Identifier: MIT
#include "../CommonUtilities/win/WinAPI.h"
#include <tchar.h>
#include <iostream>
#include <vector>

#include "../CommonUtilities/test/CrtDiagnosticsRedirect.h"
#include "Service.h"
#include "CliOptions.h"
#include "LogSetup.h"
#include "Registry.h"
#include "../Versioning/BuildId.h"
#include "../CommonUtilities/log/GlobalPolicy.h"
#include "../CommonUtilities/log/IdentificationTable.h"

TCHAR serviceName[MaxBufferLength] = TEXT("Intel PresentMon Service");

namespace
{
	// _tmain receives the executable's configured ImagePath arguments. The SCM
	// later invokes ServiceMain with the service name plus StartService args.
	// Keep the process argv alive so ServiceMain can merge both sources.
	int imagePathArgc = 0;
	TCHAR** imagePathArgv = nullptr;
}

using namespace pmon;

// common entry point whether invoked as service or as app
int CommonEntry(DWORD argc, LPTSTR* argv, bool asApp)
{
	pmon::util::test::MaybeInstallCrtAssertRedirect();
	util::log::IdentificationTable::AddThisProcess("service");
	util::log::IdentificationTable::AddThisThread("main");
	logsetup::LogChannelManager logMan_;
	// Parse command-line options. Capture diagnostics in service mode because
	// the service normally has no console to receive CLI11's stderr output.
	if (auto e = clio::Options::Init(argc, argv, !asApp); e) {
		if (!asApp) {
			const auto diagnostics = clio::Options::GetDiagnostics();
			if (!diagnostics.empty()) {
				OutputDebugStringA(diagnostics.c_str());
				OutputDebugStringA("\n");
				pmlog_error(diagnostics).no_trace();
			}
		}
		return *e;
	}
	// configure windows registry access
	Reg::SetReadonly(asApp);
	// configure logging based on CLI arguments and registry settings
	logsetup::ConfigureLogging(asApp);
	// place middleware dll discovery path into registry
	if (!asApp) {
		char path[MAX_PATH];
		if (GetModuleFileNameA(nullptr, path, (DWORD)std::size(path)) == 0) {
			pmlog_error("Failure to get path to service executable").no_trace().hr();
		}
		else {
			const auto middlewarePath = std::filesystem::path{ path }.parent_path() / "PresentMonAPI2.dll";
			Reg::Get().middlewarePath = middlewarePath.string();
		}
	}

	// annouce versioning etc.
	pmlog_info(std::format("Starting service, build #{} ({}) [{}], logging @{} (log build @{})",
		bid::BuildIdShortHash(), bid::BuildIdDirtyFlag() ? "dirty" : "clean",
		bid::BuildIdTimestamp(),
		log::GetLevelName(log::GlobalPolicy::Get().GetLogLevel()),
		log::GetLevelName(PMLOG_BUILD_LEVEL_)));

	if (const auto failCount = clio::Options::Get().recoveryFailCount.AsOptional()) {
		pmlog_warn(std::format("SCM recovery start, fail count {}.", *failCount)).no_trace();
	}

	if (asApp) {
		auto& svc = ConsoleDebugMockService::Get();
		svc.Run();
		return svc.GetErrorCode().value_or(0);
	}
	else {
		ConcreteService svc{ serviceName };
		svc.ServiceMain();
		const auto exitCode = svc.GetErrorCode().value_or(0);
		svc.ReportServiceStatus(SERVICE_STOPPED, exitCode, 0);
		// this return code is not actually effectual, but we need to return something
		return exitCode;
	}
}

// callback registered with and called by the Service Control Manager
VOID WINAPI ServiceMainCallback(DWORD argc, LPTSTR* argv)
{
	if (!imagePathArgv || imagePathArgc <= 0) {
		CommonEntry(argc, argv, false);
		return;
	}

	// argv[0] from ServiceMain is the service name, not an executable argument.
	// Preserve the process command line as the base and append only arguments
	// supplied to StartService(). TakeLast in the service options ensures the
	// StartService value overrides a duplicate ImagePath value.
	std::vector<LPTSTR> combinedArgs;
	combinedArgs.reserve(static_cast<size_t>(imagePathArgc) + (argc > 0 ? argc - 1 : 0));
	combinedArgs.insert(combinedArgs.end(), imagePathArgv, imagePathArgv + imagePathArgc);
	if (argc > 1) {
		combinedArgs.insert(combinedArgs.end(), argv + 1, argv + argc);
	}
	CommonEntry(static_cast<DWORD>(combinedArgs.size()), combinedArgs.data(), false);
}

int __cdecl _tmain(int argc, TCHAR* argv[])
{
	imagePathArgc = argc;
	imagePathArgv = argv;

	const SERVICE_TABLE_ENTRY dispatchTable[] = {
		{serviceName, static_cast<LPSERVICE_MAIN_FUNCTION>(ServiceMainCallback)},
		{NULL, NULL}
	};

	if (!StartServiceCtrlDispatcher(dispatchTable)) {
		// if registration fails with ERROR_FAILED_SERVICE_CONTROLLER_CONNECT
		// this usually means we're running as console application
		if (GetLastError() == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
			return CommonEntry(argc, argv, true);
		}
		return -1;
	}

	return 0;
}
// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/Commands.h>

#include "CaptureSession.h"
#include "CaptureSessionErrors.h"
#include "CaptureSessionSupervisor.h"
#include "MeasurementBootstrap.h"
#include "SessionCaptureInternal.h"
#include "RemoteControlServer.h"
#include "InjectionEnvironment.h"
#include "InjectionMethod.h"
#include "SessionIpcListener.h"

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCatalogDescribe.h>

#include <InjectedFramework/FrameworkEnvironment.h>

#include <Ipc/Wire.h>

#include <exception>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <signal.h>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;
using namespace std::string_literals;

namespace {
void BlockCaptureDeliverySignals_(const CaptureSessionConfig& config)
{
	sigset_t mask{};
	sigemptyset(&mask);
	sigaddset(&mask, SIGHUP);
	if (config.runOptions.timingControl == SessionTimingControl::SignalToggle) {
		sigaddset(&mask, SIGUSR1);
	}
	(void)pthread_sigmask(SIG_BLOCK, &mask, nullptr);
}
} // namespace

void RunStreamListCommand(const StreamListCommandOptions& options, std::ostream& tableOut)
{
	MeasurementBootstrap bootstrap;
	const msr::StreamCatalog& catalog = bootstrap.GetCatalog();
	const msr::StreamCatalogListOptions listOptions{.showPrivate = options.showPrivate};
	if (options.csvOutput) {
		std::ofstream file(options.csvOutput->native());
		if (!file) {
			ThrowCaptureSessionError(std::format("could not open catalog CSV output '{}'", options.csvOutput->string()),
									 1);
		}
		msr::PrintStreamCatalogCsv(file, catalog, listOptions);
		if (!file) {
			ThrowCaptureSessionError(std::format("failed writing catalog CSV to '{}'", options.csvOutput->string()), 1);
		}
		return;
	}
	msr::PrintStreamCatalog(tableOut, catalog, listOptions);
}

void RunCaptureCommand(CaptureSessionConfig config)
{
	config.Validate();
	BlockCaptureDeliverySignals_(config);

	MeasurementBootstrap bootstrap;
	const SessionLoadout loadoutPlan = bootstrap.BuildDefaultLoadout(true, config.outputOptions.allFrameCsvColumns);

	// The injected framework module set is decided once here. The snapshot capability (--enable-snapshot, or implied by
	// --agent-mode) adds inspection, which also enables pixel capture.
	const std::vector<std::string> modules = inj::RequestedFrameworkModules(config.runOptions);

	// Method selection runs before the listener starts, so an unusable runtime fails before any child can connect.
	const inj::InjectionSelectionInput selectionInput{
		.graphicsApi = config.runOptions.graphicsApi,
		.frameworkPath = config.runOptions.frameworkPath,
		.executableDirectory = ResolveExecutableDirectory(),
		.modules = modules,
	};
	const inj::InjectionSelection selection =
		inj::SelectInjectionMethods(inj::CreateInjectionMethods(config.runOptions.graphicsApi), selectionInput);
	for (const std::string& warning : selection.warnings) {
		spdlog::warn("{}", warning);
	}

	auto sessionIpcListener = std::make_unique<SessionIpcListener>(config.runOptions.overlay);
	if (config.runOptions.SnapshotEnabled()) {
		// The policy is the capture's flags: agent mode adds dump and every section; overlay adds the overlay sections.
		const RemotePolicy policy{.agentMode = config.runOptions.agentMode, .overlay = config.runOptions.overlay};
		sessionIpcListener->EnableRemoteControl(policy);
	}
	// Set before any runtime can connect: while it is off, the arbiter locks the first process that reports a
	// graphics context, which in Steam mode is rarely the game.
	if (config.runOptions.supervisorPresenterBlocklist) {
		sessionIpcListener->Frame().Arbiter().SetPresentBasedLock(true);
	}
	try {
		sessionIpcListener->Start();
	} catch (const std::exception& e) {
		ThrowCaptureSessionError(std::format("could not start the capture IPC listener: {}", e.what()), 1);
	}
	if (config.runOptions.overlay) {
		spdlog::info("overlay enabled (overlay channel on {})", sessionIpcListener->SocketSpec());
	}
	// One child environment, composed in order: the IPC endpoint, each selected method's loader edits, then the
	// session's framework log and module list. Every edit goes into the same builder, so variables that several
	// methods touch (for example LD_LIBRARY_PATH) keep all of their entries.
	using Mode = ifr::EnvironmentEdit::Mode;
	inj::EnvironmentBuilder environment;
	environment.Apply({ifr::EnvironmentEdit{
		.name = ipc::kIpcSocketEnv, .value = sessionIpcListener->SocketSpec(), .mode = Mode::Set}});
	for (const inj::SelectedInjection& injection : selection.selected) {
		injection.method->AppendEnvironment(inj::InjectionContext{.runtimeDirectory = injection.runtimeDirectory},
											environment);
		spdlog::info("{} injection runtime directory: {}", ipc::GraphicsApiToken(injection.method->Api()),
					 injection.runtimeDirectory);
	}
	environment.Apply(inj::FrameworkLogEdits(config.runOptions.childFrameworkLog));
	// PMON_MODULES lists the requested modules in the order they were added above.
	std::string moduleList;
	for (const std::string& module : modules) {
		if (!moduleList.empty()) {
			moduleList += ',';
		}
		moduleList += module;
	}
	environment.Apply(
		{ifr::EnvironmentEdit{.name = ifr::kFrameworkModulesEnv, .value = moduleList, .mode = Mode::Set}});
	const std::vector<std::string> extraEnv = environment.Entries();
	spdlog::info("injected framework modules: {}", moduleList);

	CaptureSessionSupervisorPlan spawnPlan;
	ResolveCaptureSupervisorPlan(config.runOptions, spawnPlan);

	cap::LogCaptureControlInfo(config.runOptions, config.IsSupervisorMultiWorkload());

	CaptureSession session(std::move(config), loadoutPlan, std::move(sessionIpcListener));
	session.StartCaptureControllers_();

	const pid_t supervisorPid = SpawnCaptureSupervisor(spawnPlan, extraEnv);
	spdlog::info("spawned supervisor pid={}", supervisorPid);

	session.RunCaptureLoop_(supervisorPid);
}
} // namespace pmon::lin::ses

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CliOptions.h"

#include <CommonUtilities/log/SpdlogInit.h>
#include <Ipc/Inspection.h>
#include <Session/CaptureSessionConfig.h>
#include <Session/Commands.h>
#include <Session/SessionCaptureOutputs.h>

#include <filesystem>
#include <iostream>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace cli = pmon::lin::cli;
namespace ipc = pmon::lin::ipc;
namespace util = pmon::lin::util;
namespace ses = pmon::lin::ses;

namespace {
/// InspectSection bits of the `dump` item flags; `--all` selects every item.
[[nodiscard]] uint32_t DumpSections_(const cli::Options& opt)
{
	if (opt.dumpAll) {
		return (uint32_t)ipc::InspectSection::UiTree | (uint32_t)ipc::InspectSection::Metrics |
			   ipc::kInspectSurfaceSections;
	}
	uint32_t sections = 0;
	if (opt.dumpComposed) {
		sections |= (uint32_t)ipc::InspectSection::SurfaceComposed;
	}
	if (opt.dumpSwapchain) {
		sections |= (uint32_t)ipc::InspectSection::SurfaceSwapchain;
	}
	if (opt.dumpOverlayImage) {
		sections |= (uint32_t)ipc::InspectSection::SurfaceOverlay;
	}
	if (opt.dumpUiTree) {
		sections |= (uint32_t)ipc::InspectSection::UiTree;
	}
	if (opt.dumpMetrics) {
		sections |= (uint32_t)ipc::InspectSection::Metrics;
	}
	return sections;
}

[[nodiscard]] ses::SessionRunOptions BuildSessionRunOptions_(const cli::Options& opt)
{
	ses::SessionRunOptions runOpts{};
	const bool toggleHotkey = opt.captureHotkey;
	const bool toggleSignal = opt.captureSignals;
	if (toggleHotkey) {
		runOpts.timingControl = ses::SessionTimingControl::HotkeyToggle;
		const auto& combo = *opt.captureHotkey;
		if (combo && !combo->empty()) {
			runOpts.hotkeyBindingSpec = *combo;
		} else {
			runOpts.hotkeyBindingSpec = std::string{};
		}
	} else if (toggleSignal) {
		runOpts.timingControl = ses::SessionTimingControl::SignalToggle;
	} else if (opt.duration || opt.stop) {
		runOpts.timingControl = ses::SessionTimingControl::Timed;
	}
	if (opt.duration) {
		runOpts.durationSeconds = *opt.duration;
	}
	if (opt.stop) {
		runOpts.stopSeconds = *opt.stop;
	}
	if (opt.delay) {
		runOpts.delaySeconds = *opt.delay;
	}
	const std::string frameworkDest = opt.frameworkLog ? *opt.frameworkLog : "stderr";
	const std::string frameworkLevel = opt.frameworkLogLevel ? *opt.frameworkLogLevel : *opt.logLevel;
	const std::string frameworkFormat = opt.frameworkLogFormat ? *opt.frameworkLogFormat : *opt.logFormat;
	runOpts.childFrameworkLog = ses::ChildFrameworkLogOptions{frameworkDest, frameworkLevel, frameworkFormat};
	if (opt.frameworkPath) {
		runOpts.frameworkPath = *opt.frameworkPath;
	}
	runOpts.autoKillPresentTarget = !opt.noAutokill;
	runOpts.overlay = (bool)opt.overlay;
	runOpts.graphicsApi = *opt.graphicsApi;
	runOpts.agentMode = (bool)opt.agentMode;
	runOpts.enableSnapshot = (bool)opt.enableSnapshot;
	runOpts.supervisorLayout =
		opt.steam ? ses::SessionSupervisorLayout::Supervisor : ses::SessionSupervisorLayout::Direct;
	if (opt.steam) {
		runOpts.supervisorPresenterBlocklist = true;
		runOpts.supervisorSpawnSteamClient = true;
	}
	return runOpts;
}

void RunCapture_(const cli::Options& opt)
{
	std::vector<std::string> childArgv = cli::Options::Remaining();
	if (!childArgv.empty() && childArgv.front() == "--") {
		childArgv.erase(childArgv.begin());
	}

	ses::CaptureSessionConfig config{};
	config.runOptions = BuildSessionRunOptions_(opt);
	config.outputOptions = ses::SessionCaptureOutputOptions{.writeSummary = (bool)opt.summary,
															.allFrameCsvColumns = (bool)opt.allColumns,
															.keepFirstFrame = (bool)opt.keepFirstFrame};

	if (!opt.steam) {
		if (opt.pid || opt.targetName) {
			spdlog::warn("--pid/--name are not supported in Phase 1; spawning child after '--' instead");
		}
		if (opt.childCwd) {
			config.runOptions.childWorkingDirectory = *opt.childCwd;
		} else {
			ses::ApplyGravityMarkChildDefaults(childArgv, config.runOptions);
		}
		config.runOptions.childArgv = childArgv;
	}

	config.outNameBase = opt.outname
							 ? std::filesystem::path(*opt.outname)
							 : (opt.steam ? std::filesystem::path(".") : ses::ResolveDefaultOutName(childArgv.front()));

	if (opt.steam) {
		spdlog::info("capture session: steam supervisor outname base='{}'", config.outNameBase.string());
	} else {
		spdlog::info("capture session: launched process='{}'", childArgv.front());
	}

	ses::ValidateCaptureTimingCli((bool)opt.captureHotkey, opt.captureSignals, (bool)opt.duration, (bool)opt.stop,
								  (bool)opt.delay, config.runOptions.stopSeconds, config.runOptions.delaySeconds);

	ses::RunCaptureCommand(std::move(config));
}
} // namespace

int main(int argc, const char* const* argv)
{
	if (auto err = cli::Options::Init(argc, argv, true)) {
		const auto diag = cli::Options::GetDiagnostics();
		if (*err == 0) {
			std::cout << diag;
		} else {
			std::cerr << diag;
		}
		return *err;
	}

	const auto& opt = cli::Options::Get();
	try {
		util::log::InitSpdlog(*opt.log, *opt.logFormat);
		util::log::ApplySpdlogLevel(*opt.logLevel);
	} catch (const std::exception& e) {
		std::cerr << "error: cannot initialize log destination '" << *opt.log << "': " << e.what() << '\n';
		return 1;
	}

	try {
		spdlog::info("log level set to '{}'", *opt.logLevel);
		if (opt.listStreams.Active()) {
			ses::StreamListCommandOptions listOpts{};
			listOpts.showPrivate = (bool)opt.listStreamsShowPrivate;
			if (opt.listStreamsCsv) {
				listOpts.csvOutput = *opt.listStreamsCsv;
			}
			ses::RunStreamListCommand(listOpts);
			return 0;
		}
		if (opt.snapshot.Active()) {
			ses::SnapshotCommandOptions snapshotOpts{};
			snapshotOpts.outName = *opt.snapshotOutname;
			ses::RunSnapshotCommand(snapshotOpts, std::cout);
			return 0;
		}
		if (opt.dump.Active()) {
			ses::DumpCommandOptions dumpOpts{};
			dumpOpts.outName = *opt.dumpOutname;
			dumpOpts.sections = DumpSections_(opt);
			dumpOpts.bestEffort = (bool)opt.dumpAll;
			// --all writes the manifest too, so the bundle always says what was and was not produced.
			dumpOpts.manifest = (bool)opt.dumpManifest || dumpOpts.bestEffort;
			ses::RunDumpCommand(dumpOpts, std::cout);
			return 0;
		}
		RunCapture_(opt);
		return 0;
	} catch (const ses::SessionError& e) {
		spdlog::error("{}", e.what());
		return e.ExitCode();
	} catch (const std::exception& e) {
		spdlog::error("{}", e.what());
		return 1;
	} catch (...) {
		spdlog::error("unexpected error");
		return 1;
	}
}

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CliOptions.h"

#include <CommonUtilities/log/SpdlogConsole.h>
#include <Session/CaptureSessionConfig.h>
#include <Session/Commands.h>
#include <Session/SessionCaptureOutputs.h>

#include <filesystem>
#include <iostream>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace cli = pmon::lin::cli;
namespace util = pmon::lin::util;
namespace ses = pmon::lin::ses;

namespace {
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
	const std::string layerDest = opt.layerLog ? *opt.layerLog : "stderr";
	const std::string layerLevel = opt.layerLogLevel ? *opt.layerLogLevel : *opt.logLevel;
	runOpts.childLayerLog = ses::ChildLayerLogOptions{layerDest, layerLevel};
	if (opt.layerPath) {
		runOpts.layerPath = *opt.layerPath;
	}
	runOpts.autoKillPresentTarget = !opt.noAutokill;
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
	config.outputOptions = ses::SessionCaptureOutputOptions{.writeSummary = static_cast<bool>(opt.summary),
															.allFrameCsvColumns = static_cast<bool>(opt.allColumns),
															.keepFirstFrame = static_cast<bool>(opt.keepFirstFrame)};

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
		spdlog::info("capture session: child supervisor target='{}'", childArgv.front());
	}

	ses::ValidateCaptureTimingCli(static_cast<bool>(opt.captureHotkey), opt.captureSignals,
								  static_cast<bool>(opt.duration), static_cast<bool>(opt.stop),
								  static_cast<bool>(opt.delay), config.runOptions.stopSeconds,
								  config.runOptions.delaySeconds);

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
	util::log::InitSpdlogConsole();
	util::log::ApplySpdlogLevel(*opt.logLevel);

	try {
		spdlog::info("log level set to '{}'", *opt.logLevel);
		if (opt.listStreams.Active()) {
			ses::StreamListCommandOptions listOpts{};
			listOpts.showPrivate = static_cast<bool>(opt.listStreamsShowPrivate);
			if (opt.listStreamsCsv) {
				listOpts.csvOutput = *opt.listStreamsCsv;
			}
			ses::RunStreamListCommand(listOpts);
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

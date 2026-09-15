// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/Commands.h>

#include "CaptureSession.h"
#include "CaptureSessionErrors.h"
#include "CaptureSessionSupervisor.h"
#include "MeasurementBootstrap.h"
#include "SessionCaptureInternal.h"

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCatalogDescribe.h>

#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <signal.h>
#include <spdlog/spdlog.h>
#include <vector>

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;
namespace vkp = pmon::lin::vkp;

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

void PrintStreamCatalog_(const msr::StreamCatalog& catalog, const msr::StreamCatalogListOptions& listOptions,
						 std::ostream& out)
{
	msr::PrintStreamCatalog(out, catalog, listOptions);
}

[[nodiscard]] std::vector<std::string> BuildLayerEnvironFromHost_(vkp::VulkanCaptureHost& host,
																  const std::string_view layerDir,
																  const std::optional<ChildLayerLogOptions>& layerLog)
{
	const vkp::VulkanLayerLogEnviron* logPtr = nullptr;
	vkp::VulkanLayerLogEnviron logEnviron{};
	if (layerLog) {
		logEnviron.destination = layerLog->destination;
		logEnviron.level = layerLog->level;
		logPtr = &logEnviron;
	}
	return host.BuildLayerEnvironExtra(layerDir, logPtr);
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
	PrintStreamCatalog_(catalog, listOptions, tableOut);
}

void RunCaptureCommand(CaptureSessionConfig config)
{
	config.Validate();
	BlockCaptureDeliverySignals_(config);

	MeasurementBootstrap bootstrap;
	const SessionLoadout loadoutPlan = bootstrap.BuildDefaultLoadout(true, config.outputOptions.allFrameCsvColumns);

	const std::string layerDir = MeasurementBootstrap::ResolveLayerDirectory(config);
	if (layerDir.empty()) {
		ThrowCaptureSessionError("could not resolve absolute layer directory (use --layer-path)", 1);
	}

	auto captureHost = std::make_unique<vkp::VulkanCaptureHost>();
	captureHost->StartIpc();
	const std::vector<std::string> extraEnv =
		BuildLayerEnvironFromHost_(*captureHost, layerDir, config.runOptions.childLayerLog);
	if (extraEnv.empty()) {
		ThrowCaptureSessionError("could not build Vulkan layer environment (presenter IPC not ready)", 1);
	}
	spdlog::info("Vulkan layer directory: {}", layerDir);

	CaptureSessionSupervisorPlan spawnPlan;
	ResolveCaptureSupervisorPlan(config.runOptions, spawnPlan);

	cap::LogCaptureControlInfo(config.runOptions, config.IsSupervisorMultiWorkload());

	CaptureSession session(std::move(config), loadoutPlan, std::move(captureHost));
	session.StartCaptureControllers_();

	const pid_t supervisorPid = SpawnCaptureSupervisor(spawnPlan, extraEnv);
	spdlog::info("spawned supervisor pid={}", supervisorPid);

	session.RunCaptureLoop_(supervisorPid);
}
} // namespace pmon::lin::ses

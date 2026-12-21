// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "InjectedModuleComposition.h"

#include "InjectedModuleTable.h"

#include <VulkanLayerCore/LayerEntrypoints.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Log.h>
#include <InjectedFramework/Framework.h>

#include <Ipc/Wire.h>

#include <CommonUtilities/log/LogLevel.h>

#include <cstdlib>
#include <exception>
#include <mutex>
#include <string>

namespace pmon::lin::vlay {
using namespace util;

namespace {
/// Guards the one-time composition.
std::once_flag gComposeOnce_;
} // namespace

void EnsureInjectedModulesComposed()
{
	std::call_once(gComposeOnce_, [] {
		// Runs inside a loader entry point: nothing may escape into the application, so a failed composition
		// leaves a pass-through layer.
		try {
			// Leaked on purpose (like the core state): detours and the IPC I/O thread may still run during
			// process exit, and the layer module is never unloaded (-z nodelete).
			auto* runtime = new ifr::Framework(ifr::ReadFrameworkConfig(
				ipc::GraphicsApi::Vulkan, [](const char* name) -> const char* { return std::getenv(name); },
#ifdef PMON_IPC_TEST_BUILD_SALT
				ipc::LocalBuildIdentity(PMON_IPC_TEST_BUILD_SALT)
#else
				ipc::LocalBuildIdentity()
#endif
					));
			runtime->QuiesceAtExit();
			const ifr::FrameworkConfig& config = runtime->Config();
			ifr::Log(log::Level::Info, "injected framework runtime composing modules ({}={}, {}={})", ifr::kFrameworkModulesEnv,
					 config.modulesFromEnvironment ? std::getenv(ifr::kFrameworkModulesEnv) : "<unset>", ipc::kIpcSocketEnv,
					 runtime->Transport().Configured() ? config.ipc.socketSpec : std::string("<unset>"));
			InstallInjectedModuleComposition(ComposeVulkanAdapters(*runtime));
		} catch (const std::exception& e) {
			ifr::Log(log::Level::Error, "injected framework composition failed; the layer passes calls through: {}", e.what());
			InstallInjectedModuleComposition(InjectedModuleComposition{});
		}
	});
}
} // namespace pmon::lin::vlay

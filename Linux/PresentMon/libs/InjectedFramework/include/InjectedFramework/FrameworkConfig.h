// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/ClientRuntime.h>

#include <functional>
#include <string>
#include <vector>

namespace pmon::lin::ifr {
/// Immutable per-process injected framework settings, read once from the environment `presentmon` wrote.
struct FrameworkConfig
{
	/// API this injected framework intercepts.
	ipc::GraphicsApi api = ipc::GraphicsApi::Unknown;
	/// Requested module tokens (PMON_MODULES, or kDefaultModules when unset), deduplicated, request order.
	std::vector<std::string> modules;
	/// True when PMON_MODULES was set (false: the default module set applies).
	bool modulesFromEnvironment = false;
	/// IPC transport settings (PMON_IPC_SOCKET and build identity).
	ipc::ClientConfig ipc;
	/// True when `module` was requested.
	[[nodiscard]] bool Requests(const std::string& module) const;
};

/// Returns the value of an environment variable or null (std::getenv in production; tests pass a map).
using EnvLookup = std::function<const char*(const char*)>;

/// Splits a comma-separated module list into trimmed, lowercase, non-empty, deduplicated tokens.
[[nodiscard]] std::vector<std::string> ParseModuleList(const std::string& text);
/// Reads the injected framework settings for `api` through `lookup`; `build` is the identity reported in Hello.
[[nodiscard]] FrameworkConfig ReadFrameworkConfig(ipc::GraphicsApi api, const EnvLookup& lookup,
												  const ipc::BuildIdentity& build = ipc::LocalBuildIdentity());

/// One row of a injected framework's module table as composed in this process.
struct ModuleStatus
{
	/// Module token.
	std::string name;
	/// True when the module was requested and installed.
	bool enabled = false;
	/// False for a requested token this injected framework's module table does not implement.
	bool implemented = true;
};

/// Composition outcome for framework.describe: the module table and warnings.
struct CompositionReport
{
	/// Module table rows in hook order, then unimplemented requested tokens.
	std::vector<ModuleStatus> modules;
	/// Human-readable composition warnings (e.g. unimplemented modules).
	std::vector<std::string> warnings;
};
} // namespace pmon::lin::ifr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "InjectionEnvironment.h"

#include <Ipc/Wire.h>
#include <Session/SessionRun.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::ses::inj {
/// Inputs an injection method needs to check and prepare its runtime for one launch.
struct InjectionContext
{
	/// Absolute directory holding this method's runtime artifacts (for Vulkan, the manifest and the library).
	std::string runtimeDirectory{};
};

/** One graphics API's injection runtime as Session sees it. A method describes only how its runtime loads into a
 * child (validation and environment edits). The API-neutral IPC and log environment is added by the session. */
class IInjectionMethod
{
public:
	virtual ~IInjectionMethod() = default;
	/// Graphics API this method injects; its token names the method in logs and warnings.
	[[nodiscard]] virtual ipc::GraphicsApi Api() const = 0;
	/// Directory name under the presentmon executable where this method's runtime lives by default.
	[[nodiscard]] virtual std::string DefaultRuntimeSubdir() const = 0;
	/// Empty when the runtime in `context` can be injected; otherwise a user-facing reason naming the missing artifact.
	[[nodiscard]] virtual std::optional<std::string> Validate(const InjectionContext& context) const = 0;
	/// True when this method's runtime implements the PMON_MODULES token `module`. Default true: the runtime reports a
	/// token it does not implement itself (framework.describe warning), so a method overrides this only for a subset.
	[[nodiscard]] virtual bool ImplementsModule(const std::string&) const { return true; }
	/// Adds this method's environment edits so children load its runtime. Call only after `Validate` succeeded.
	virtual void AppendEnvironment(const InjectionContext& context, EnvironmentBuilder& environment) const = 0;
};

/// One method chosen for this launch, with the runtime directory that passed its validation.
struct SelectedInjection
{
	/// Method that contributes environment edits and reports its API.
	std::unique_ptr<IInjectionMethod> method{};
	/// Absolute runtime directory the method loads from.
	std::string runtimeDirectory{};
};

/// Everything that decides which injection methods run for a launch and where they load from.
struct InjectionSelectionInput
{
	/// `--graphics-api` token. `auto` keeps every method whose runtime validates; any other token must validate.
	std::string graphicsApi{};
	/// `--framework-path`; when set it is the runtime directory of every selected method.
	std::optional<std::string> frameworkPath{};
	/// Directory of the presentmon executable; default runtime directories are this path plus each method's subdir.
	std::string executableDirectory{};
	/// PMON_MODULES tokens the capture requests (the provider-declared modules, plus overlay and inspection when
	/// enabled).
	std::vector<std::string> modules{};
};

/// Result of selecting injection methods: the methods that run, and warnings the caller should log.
struct InjectionSelection
{
	/// Methods that validated, in candidate order; never empty on return.
	std::vector<SelectedInjection> selected{};
	/// Non-fatal findings: a disabled method under `auto`, or a requested module a selected method lacks.
	std::vector<std::string> warnings{};
};

/// PMON_MODULES tokens a capture requests: the modules the registered providers need (RequiredInjectedModules, which
/// include present); overlay when `overlay`; when the snapshot capability is on (`SnapshotEnabled`, which
/// `--agent-mode` implies), inspection under agent mode and composed-only inspection otherwise.
[[nodiscard]] std::vector<std::string> RequestedFrameworkModules(const SessionRunOptions& options);

/// Candidate methods for `--graphics-api` (`auto` or `vulkan` -> Vulkan). Throws a capture-session error with exit code
/// 2 for `opengl` (its runtime is not installed yet) and for unknown tokens. Does not check installation.
[[nodiscard]] std::vector<std::unique_ptr<IInjectionMethod>> CreateInjectionMethods(const std::string& graphicsApi);

/// Keeps the candidates whose runtime validates for this launch. An explicit API that fails validation throws (exit
/// code 1); under `auto` a failing method becomes a warning, and throws only when no method remains.
[[nodiscard]] InjectionSelection SelectInjectionMethods(std::vector<std::unique_ptr<IInjectionMethod>> candidates,
														const InjectionSelectionInput& input);
} // namespace pmon::lin::ses::inj

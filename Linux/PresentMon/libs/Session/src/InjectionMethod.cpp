// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "InjectionMethod.h"

#include "CaptureSessionErrors.h"

#include <InjectedFramework/FrameworkEnvironment.h>
#include <Measurement/InjectedModuleRequirements.h>
#include <VulkanSession/LayerIdentity.h>
#include <VulkanSession/LoaderEnvironment.h>

#include <filesystem>
#include <format>
#include <string>

namespace fs = std::filesystem;

namespace pmon::lin::ses::inj {
using namespace std::string_literals;

namespace {
/// Vulkan injection: the layer is found through the Vulkan loader's manifest search paths.
class VulkanMethod final : public IInjectionMethod
{
public:
	[[nodiscard]] ipc::GraphicsApi Api() const override { return ipc::GraphicsApi::Vulkan; }
	[[nodiscard]] std::string DefaultRuntimeSubdir() const override { return vlay::ses::kDefaultRuntimeSubdir; }
	[[nodiscard]] std::optional<std::string> Validate(const InjectionContext& context) const override
	{
		return vlay::ses::ValidateRuntimeDirectory(context.runtimeDirectory);
	}
	void AppendEnvironment(const InjectionContext& context, EnvironmentBuilder& environment) const override
	{
		environment.Apply(vlay::ses::LoaderEnvironmentEdits(context.runtimeDirectory));
	}
};
} // namespace

std::vector<std::string> RequestedFrameworkModules(const SessionRunOptions& options)
{
	// Providers declare the modules their measurement needs (present, and so on); the capture adds its own.
	std::vector<std::string> modules = msr::RequiredInjectedModules();
	if (options.overlay) {
		modules.emplace_back(ifr::kOverlayModule);
	}
	if (options.SnapshotEnabled()) {
		// Agent mode may dump every section, so it gets the full module; a snapshot alone needs only the composed
		// image.
		modules.emplace_back(options.agentMode ? ifr::kInspectionModule : ifr::kInspectionComposedModule);
	}
	return modules;
}

std::vector<std::unique_ptr<IInjectionMethod>> CreateInjectionMethods(const std::string& graphicsApi)
{
	// `auto` returns every method this build implements. Today that is Vulkan only, so `auto` and `vulkan` coincide.
	if (graphicsApi == "auto"s || graphicsApi == "vulkan"s) {
		std::vector<std::unique_ptr<IInjectionMethod>> methods;
		methods.push_back(std::make_unique<VulkanMethod>());
		return methods;
	}
	if (graphicsApi == "opengl"s) {
		ThrowCaptureSessionError("--graphics-api opengl: the OpenGL injection runtime is not installed", 2);
	}
	ThrowCaptureSessionError(std::format("--graphics-api '{}': expected auto, vulkan, or opengl", graphicsApi), 2);
}

InjectionSelection SelectInjectionMethods(std::vector<std::unique_ptr<IInjectionMethod>> candidates,
										  const InjectionSelectionInput& input)
{
	const bool explicitApi = input.graphicsApi != "auto"s;
	InjectionSelection result;
	std::vector<std::string> rejections;
	for (std::unique_ptr<IInjectionMethod>& method : candidates) {
		// Runtime directory: --framework-path wins; otherwise the executable directory plus the method's default
		// subdir.
		std::string runtimeDirectory;
		if (input.frameworkPath) {
			runtimeDirectory = *input.frameworkPath;
		} else if (!input.executableDirectory.empty()) {
			runtimeDirectory = (fs::path(input.executableDirectory) / method->DefaultRuntimeSubdir()).string();
		}
		runtimeDirectory = ResolveAbsoluteDirectory(runtimeDirectory);

		// An unresolvable directory is a validation failure, so it follows the same explicit/auto policy.
		std::optional<std::string> problem;
		if (runtimeDirectory.empty()) {
			problem = "could not resolve absolute layer directory (use --framework-path)"s;
		} else {
			problem = method->Validate(InjectionContext{.runtimeDirectory = runtimeDirectory});
		}
		if (problem) {
			if (explicitApi) {
				ThrowCaptureSessionError(*problem, 1);
			}
			// Under auto a missing runtime is survivable while another method validates, so it is only reported.
			result.warnings.push_back(
				std::format("{} injection disabled: {}", ipc::GraphicsApiToken(method->Api()), *problem));
			rejections.push_back(*problem);
			continue;
		}
		result.selected.push_back(SelectedInjection{.method = std::move(method), .runtimeDirectory = runtimeDirectory});
	}
	if (result.selected.empty()) {
		std::string message;
		for (const std::string& rejection : rejections) {
			if (!message.empty()) {
				message += "; ";
			}
			message += rejection;
		}
		ThrowCaptureSessionError(message, 1);
	}

	// A module a selected method does not implement stays requested in PMON_MODULES; the child ignores it and this
	// warning says so up front rather than leaving the mismatch to appear only inside the child.
	for (const SelectedInjection& injection : result.selected) {
		for (const std::string& module : input.modules) {
			if (!injection.method->ImplementsModule(module)) {
				result.warnings.push_back(std::format("module '{}' is not implemented by the {} injection method",
													  module, ipc::GraphicsApiToken(injection.method->Api())));
			}
		}
	}
	return result;
}
} // namespace pmon::lin::ses::inj

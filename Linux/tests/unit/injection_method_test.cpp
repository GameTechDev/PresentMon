// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "InjectionEnvironment.h"
#include "InjectionMethod.h"

#include <InjectedFramework/FrameworkEnvironment.h>
#include <Ipc/Wire.h>
#include <Measurement/InjectedModuleRequirements.h>
#include <Session/SessionCaptureOutputs.h>
#include <Session/SessionRun.h>
#include <VulkanSession/LayerIdentity.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace inj = pmon::lin::ses::inj;
namespace ipc = pmon::lin::ipc;
namespace ses = pmon::lin::ses;
namespace ifr = pmon::lin::ifr;
namespace msr = pmon::lin::msr;
using Mode = ifr::EnvironmentEdit::Mode;

namespace {
/// Test double for a second graphics API. Validation outcome and implemented modules are fixed per instance.
class FakeMethod final : public inj::IInjectionMethod
{
public:
	/// `problem` is returned by Validate (empty means valid); `modules` are the PMON_MODULES tokens it implements.
	FakeMethod(ipc::GraphicsApi api, std::optional<std::string> problem, std::vector<std::string> modules)
		: api_(api)
		, problem_(std::move(problem))
		, modules_(std::move(modules))
	{}

	[[nodiscard]] ipc::GraphicsApi Api() const override { return api_; }
	[[nodiscard]] std::string DefaultRuntimeSubdir() const override { return "fakelayer"; }
	[[nodiscard]] std::optional<std::string> Validate(const inj::InjectionContext&) const override { return problem_; }
	[[nodiscard]] bool ImplementsModule(const std::string& module) const override
	{
		return std::ranges::find(modules_, module) != modules_.end();
	}
	void AppendEnvironment(const inj::InjectionContext& context, inj::EnvironmentBuilder& environment) const override
	{
		environment.Apply({ifr::EnvironmentEdit{
			.name = "PMON_TEST_FAKE_LIST", .value = context.runtimeDirectory, .mode = Mode::PrependPath}});
	}
private:
	/// Graphics API this fake reports.
	ipc::GraphicsApi api_;
	/// Validation failure reason, or empty when the fake validates.
	std::optional<std::string> problem_;
	/// Module tokens the fake implements.
	std::vector<std::string> modules_;
};

/// Empty directory under the system temp dir; any previous run's content is removed first.
[[nodiscard]] fs::path MakeRoot_(const std::string& name)
{
	const fs::path root = fs::temp_directory_path() / ("pmon_injection_method_test_" + name);
	fs::remove_all(root);
	fs::create_directories(root);
	return root;
}

/// Creates `dir` with both Vulkan runtime artifacts present, so the Vulkan method validates it.
void MakeCompleteRuntime_(const fs::path& dir)
{
	fs::create_directories(dir);
	{
		std::ofstream manifest(dir / pmon::lin::vlay::ses::kManifestFileName);
		manifest << "{}";
	}
	{
		std::ofstream library(dir / pmon::lin::vlay::ses::kLibraryFileName);
		library << "elf";
	}
}

/// Copy of `modules` in sorted order, for comparing module lists without depending on their order.
[[nodiscard]] std::vector<std::string> Sorted_(std::vector<std::string> modules)
{
	std::ranges::sort(modules);
	return modules;
}

/// Single Vulkan candidate, the one `CreateInjectionMethods("vulkan")` returns.
[[nodiscard]] std::vector<std::unique_ptr<inj::IInjectionMethod>> VulkanCandidates_()
{
	return inj::CreateInjectionMethods("vulkan");
}

/// Input for one launch with the given token and no default-directory inputs.
[[nodiscard]] inj::InjectionSelectionInput Input_(const std::string& graphicsApi,
												  std::optional<std::string> frameworkPath,
												  std::vector<std::string> modules = {"present"})
{
	return inj::InjectionSelectionInput{
		.graphicsApi = graphicsApi,
		.frameworkPath = std::move(frameworkPath),
		.executableDirectory = {},
		.modules = std::move(modules),
	};
}
} // namespace

TEST_CASE("CreateInjectionMethods maps auto and vulkan to the Vulkan method", "[unit][ci][injection_method]")
{
	for (const std::string token : {"auto", "vulkan"}) {
		const auto methods = inj::CreateInjectionMethods(token);
		REQUIRE(methods.size() == 1);
		REQUIRE(methods[0]->Api() == ipc::GraphicsApi::Vulkan);
		REQUIRE(methods[0]->DefaultRuntimeSubdir() == "vklayer");
		REQUIRE(methods[0]->ImplementsModule("present"));
		REQUIRE(methods[0]->ImplementsModule("overlay"));
		REQUIRE(methods[0]->ImplementsModule("inspection"));
		REQUIRE(methods[0]->ImplementsModule("inspection-composed"));
	}
}

TEST_CASE("registered providers declare the present module exactly once", "[unit][ci][injection_method]")
{
	const std::vector<std::string> required = msr::RequiredInjectedModules();
	REQUIRE(std::ranges::contains(required, std::string{ifr::kPresentModule}));
	const std::vector<std::string> sorted = Sorted_(required);
	REQUIRE(std::ranges::adjacent_find(sorted) == sorted.end());
}

TEST_CASE("CreateInjectionMethods rejects opengl and unknown tokens with exit code 2", "[unit][ci][injection_method]")
{
	bool threwOpenGl = false;
	try {
		(void)inj::CreateInjectionMethods("opengl");
	} catch (const ses::SessionError& e) {
		threwOpenGl = true;
		REQUIRE(e.ExitCode() == 2);
		REQUIRE(std::string{e.what()}.contains("not installed"));
	}
	REQUIRE(threwOpenGl);

	bool threwUnknown = false;
	try {
		(void)inj::CreateInjectionMethods("metal");
	} catch (const ses::SessionError& e) {
		threwUnknown = true;
		REQUIRE(e.ExitCode() == 2);
		REQUIRE(std::string{e.what()}.contains("expected auto, vulkan, or opengl"));
	}
	REQUIRE(threwUnknown);
}

TEST_CASE("auto keeps the method whose runtime validates and warns about the one that does not",
		  "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("auto_drop");
	MakeCompleteRuntime_(root);

	std::vector<std::unique_ptr<inj::IInjectionMethod>> candidates;
	candidates.push_back(std::make_unique<FakeMethod>(ipc::GraphicsApi::OpenGl, std::string{"no gl runtime"},
													  std::vector<std::string>{}));
	candidates.push_back(std::move(VulkanCandidates_().front()));

	const inj::InjectionSelection selection =
		inj::SelectInjectionMethods(std::move(candidates), Input_("auto", root.string()));

	REQUIRE(selection.selected.size() == 1);
	REQUIRE(selection.selected[0].method->Api() == ipc::GraphicsApi::Vulkan);
	REQUIRE(selection.warnings.size() == 1);
	REQUIRE(selection.warnings[0] == "opengl injection disabled: no gl runtime");
	fs::remove_all(root);
}

TEST_CASE("explicit vulkan that fails validation is an error with exit code 1", "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("explicit_missing");

	bool threw = false;
	try {
		(void)inj::SelectInjectionMethods(VulkanCandidates_(), Input_("vulkan", root.string()));
	} catch (const ses::SessionError& e) {
		threw = true;
		REQUIRE(e.ExitCode() == 1);
		REQUIRE(std::string{e.what()}.contains("has no VkLayer_PresentMon.json"));
	}
	REQUIRE(threw);
	fs::remove_all(root);
}

TEST_CASE("auto with no usable method is an error that names every rejection", "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("auto_none");

	std::vector<std::unique_ptr<inj::IInjectionMethod>> candidates;
	candidates.push_back(std::make_unique<FakeMethod>(ipc::GraphicsApi::OpenGl, std::string{"alpha missing"},
													  std::vector<std::string>{}));
	candidates.push_back(std::move(VulkanCandidates_().front()));

	bool threw = false;
	try {
		(void)inj::SelectInjectionMethods(std::move(candidates), Input_("auto", root.string()));
	} catch (const ses::SessionError& e) {
		threw = true;
		REQUIRE(e.ExitCode() == 1);
		REQUIRE(std::string{e.what()}.contains("alpha missing"));
		REQUIRE(std::string{e.what()}.contains("has no VkLayer_PresentMon.json"));
	}
	REQUIRE(threw);
	fs::remove_all(root);
}

TEST_CASE("default runtime directory is the executable directory plus the method subdir",
		  "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("exe_default");
	const fs::path exeDir = root / "bin";
	MakeCompleteRuntime_(exeDir / "vklayer");

	inj::InjectionSelectionInput input = Input_("vulkan", std::nullopt);
	input.executableDirectory = exeDir.string();
	const inj::InjectionSelection selection = inj::SelectInjectionMethods(VulkanCandidates_(), input);

	REQUIRE(selection.selected.size() == 1);
	REQUIRE(selection.selected[0].runtimeDirectory == ses::ResolveAbsoluteDirectory((exeDir / "vklayer").string()));
	fs::remove_all(root);
}

TEST_CASE("frameworkPath overrides the default directory for every selected method", "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("framework_path");
	const fs::path override = root / "custom";
	MakeCompleteRuntime_(override);

	inj::InjectionSelectionInput input = Input_("vulkan", override.string());
	input.executableDirectory = (root / "bin").string();
	const inj::InjectionSelection selection = inj::SelectInjectionMethods(VulkanCandidates_(), input);

	REQUIRE(selection.selected.size() == 1);
	REQUIRE(selection.selected[0].runtimeDirectory == ses::ResolveAbsoluteDirectory(override.string()));
	fs::remove_all(root);
}

TEST_CASE("no executable directory and no frameworkPath is an unresolvable directory", "[unit][ci][injection_method]")
{
	bool threw = false;
	try {
		(void)inj::SelectInjectionMethods(VulkanCandidates_(), Input_("vulkan", std::nullopt));
	} catch (const ses::SessionError& e) {
		threw = true;
		REQUIRE(e.ExitCode() == 1);
		REQUIRE(std::string{e.what()}.contains("could not resolve absolute layer directory"));
	}
	REQUIRE(threw);
}

TEST_CASE("a requested module the selected method does not implement is warned per method",
		  "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("module_warning");
	MakeCompleteRuntime_(root);

	std::vector<std::unique_ptr<inj::IInjectionMethod>> candidates;
	candidates.push_back(
		std::make_unique<FakeMethod>(ipc::GraphicsApi::OpenGl, std::nullopt, std::vector<std::string>{"present"}));
	candidates.push_back(std::move(VulkanCandidates_().front()));

	const inj::InjectionSelection selection = inj::SelectInjectionMethods(
		std::move(candidates), Input_("auto", root.string(), {"present", "overlay", "inspection"}));

	REQUIRE(selection.selected.size() == 2);
	REQUIRE(selection.warnings.size() == 2);
	REQUIRE(selection.warnings[0] == "module 'overlay' is not implemented by the opengl injection method");
	REQUIRE(selection.warnings[1] == "module 'inspection' is not implemented by the opengl injection method");
	fs::remove_all(root);
}

TEST_CASE("selected Vulkan method contributes the loader edits to the child environment",
		  "[unit][ci][injection_method]")
{
	const fs::path root = MakeRoot_("loader_edits");
	MakeCompleteRuntime_(root);

	const inj::InjectionSelection selection =
		inj::SelectInjectionMethods(VulkanCandidates_(), Input_("vulkan", root.string()));
	REQUIRE(selection.selected.size() == 1);

	inj::EnvironmentBuilder environment;
	selection.selected[0].method->AppendEnvironment(
		inj::InjectionContext{.runtimeDirectory = selection.selected[0].runtimeDirectory}, environment);

	const std::string dir = selection.selected[0].runtimeDirectory;
	const std::vector<std::string> entries = environment.Entries();
	const auto hasEntryStartingWith = [&entries](const std::string& prefix) {
		return std::ranges::any_of(entries, [&prefix](const std::string& entry) { return entry.starts_with(prefix); });
	};
	REQUIRE(hasEntryStartingWith("VK_LAYER_PATH=" + dir));
	REQUIRE(hasEntryStartingWith("VK_ADD_LAYER_PATH=" + dir));
	REQUIRE(hasEntryStartingWith("LD_LIBRARY_PATH=" + dir));
	REQUIRE(hasEntryStartingWith(std::string{"VK_INSTANCE_LAYERS="} + pmon::lin::vlay::ses::kLayerName));
	fs::remove_all(root);
}

TEST_CASE("snapshot capability picks composed-only inspection, agent mode picks full inspection",
		  "[unit][ci][injection_method]")
{
	// Expected modules are the providers' requirements plus the policy tokens each option adds. The requirements come
	// from the registered providers, so a provider that needs a module never edits this test.
	const std::vector<std::string> required = msr::RequiredInjectedModules();
	struct Case
	{
		bool overlay;
		bool agentMode;
		bool enableSnapshot;
		std::vector<std::string> policy;
		bool snapshot;
	};
	const std::vector<Case> cases{
		{false, false, false, {}, false},
		{true, false, false, {ifr::kOverlayModule}, false},
		{false, false, true, {ifr::kInspectionComposedModule}, true},
		{true, false, true, {ifr::kOverlayModule, ifr::kInspectionComposedModule}, true},
		{false, true, false, {ifr::kInspectionModule}, true},
		{true, true, false, {ifr::kOverlayModule, ifr::kInspectionModule}, true},
		{false, true, true, {ifr::kInspectionModule}, true},
		{true, true, true, {ifr::kOverlayModule, ifr::kInspectionModule}, true},
	};
	for (const Case& c : cases) {
		ses::SessionRunOptions options{};
		options.overlay = c.overlay;
		options.agentMode = c.agentMode;
		options.enableSnapshot = c.enableSnapshot;
		std::vector<std::string> expected = required;
		expected.insert(expected.end(), c.policy.begin(), c.policy.end());
		INFO("overlay=" << c.overlay << " agentMode=" << c.agentMode << " enableSnapshot=" << c.enableSnapshot);
		CHECK(Sorted_(inj::RequestedFrameworkModules(options)) == Sorted_(expected));
		CHECK(options.SnapshotEnabled() == c.snapshot);
	}
}

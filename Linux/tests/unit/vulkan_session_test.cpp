// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanSession/LayerIdentity.h>
#include <VulkanSession/LoaderEnvironment.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
namespace vls = pmon::lin::vlay::ses;
namespace ifr = pmon::lin::ifr;

namespace {
/// Fresh empty directory under the system temp dir, named after the test case.
[[nodiscard]] fs::path MakeRuntimeDir_(const std::string& name)
{
	const fs::path dir = fs::temp_directory_path() / ("pmon_vulkan_session_test_" + name);
	fs::remove_all(dir);
	fs::create_directories(dir);
	return dir;
}

/// Creates an empty regular file at `path` so the validation sees it as present.
void TouchFile_(const fs::path& path)
{
	std::ofstream out(path);
	out << "present";
}
} // namespace

TEST_CASE("Vulkan session identity names the layer, manifest, library and default subdir", "[unit][ci][vulkan_session]")
{
	REQUIRE(std::string{vls::kLayerName} == "VK_LAYER_PMON_present");
	REQUIRE(std::string{vls::kManifestFileName} == "VkLayer_PresentMon.json");
	REQUIRE(std::string{vls::kLibraryFileName} == "libpmon_vulkan_layer.so");
	REQUIRE(std::string{vls::kDefaultRuntimeSubdir} == "vklayer");
}

TEST_CASE("ValidateRuntimeDirectory reports a missing manifest", "[unit][ci][vulkan_session]")
{
	const fs::path dir = MakeRuntimeDir_("missing_manifest");
	TouchFile_(dir / vls::kLibraryFileName);
	const auto problem = vls::ValidateRuntimeDirectory(dir.string());
	REQUIRE(problem.has_value());
	REQUIRE(problem->contains("VkLayer_PresentMon.json"));
	REQUIRE(problem->contains("--framework-path"));
	fs::remove_all(dir);
}

TEST_CASE("ValidateRuntimeDirectory reports a missing library", "[unit][ci][vulkan_session]")
{
	const fs::path dir = MakeRuntimeDir_("missing_library");
	TouchFile_(dir / vls::kManifestFileName);
	const auto problem = vls::ValidateRuntimeDirectory(dir.string());
	REQUIRE(problem.has_value());
	REQUIRE(problem->contains("libpmon_vulkan_layer.so"));
	fs::remove_all(dir);
}

TEST_CASE("ValidateRuntimeDirectory accepts a directory with both artifacts", "[unit][ci][vulkan_session]")
{
	const fs::path dir = MakeRuntimeDir_("complete");
	TouchFile_(dir / vls::kManifestFileName);
	TouchFile_(dir / vls::kLibraryFileName);
	REQUIRE_FALSE(vls::ValidateRuntimeDirectory(dir.string()).has_value());
	fs::remove_all(dir);
}

TEST_CASE("ValidateRuntimeDirectory rejects a directory that does not exist", "[unit][ci][vulkan_session]")
{
	const fs::path dir = fs::temp_directory_path() / "pmon_vulkan_session_test_absent_dir";
	fs::remove_all(dir);
	REQUIRE(vls::ValidateRuntimeDirectory(dir.string()).has_value());
}

TEST_CASE("LoaderEnvironmentEdits prepends the loader paths and the layer name in order", "[unit][ci][vulkan_session]")
{
	const std::string dir = "/opt/pmon/vklayer";
	const std::vector<ifr::EnvironmentEdit> edits = vls::LoaderEnvironmentEdits(dir);
	REQUIRE(edits.size() == 4);

	REQUIRE(edits[0].name == "VK_LAYER_PATH");
	REQUIRE(edits[1].name == "VK_ADD_LAYER_PATH");
	REQUIRE(edits[2].name == "LD_LIBRARY_PATH");
	REQUIRE(edits[3].name == "VK_INSTANCE_LAYERS");

	REQUIRE(edits[0].value == dir);
	REQUIRE(edits[1].value == dir);
	REQUIRE(edits[2].value == dir);
	REQUIRE(edits[3].value == std::string{vls::kLayerName});

	for (const ifr::EnvironmentEdit& edit : edits) {
		REQUIRE(edit.mode == ifr::EnvironmentEdit::Mode::PrependPath);
	}
}

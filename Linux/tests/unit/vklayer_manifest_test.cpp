// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanSession/LayerIdentity.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

namespace {
[[nodiscard]] std::string ReadFile(const std::filesystem::path& path)
{
	std::ifstream input(path);
	REQUIRE(input);
	std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
	return contents;
}

[[nodiscard]] std::string ManifestLibraryPath(const std::string& json)
{
	const std::string key = "\"library_path\"";
	const std::size_t keyPos = json.find(key);
	REQUIRE(keyPos != std::string::npos);
	const std::size_t colon = json.find(':', keyPos + key.size());
	REQUIRE(colon != std::string::npos);
	const std::size_t openQuote = json.find('"', colon + 1);
	REQUIRE(openQuote != std::string::npos);
	const std::size_t closeQuote = json.find('"', openQuote + 1);
	REQUIRE(closeQuote != std::string::npos);
	return json.substr(openQuote + 1, closeQuote - openQuote - 1);
}
} // namespace

TEST_CASE("packaged Vulkan layer manifest resolves library relative to manifest", "[unit][ci]")
{
	const std::filesystem::path manifestPath =
		std::filesystem::path(PMON_PRESENTMON_EXE).parent_path() / "vklayer" / "VkLayer_PresentMon.json";
	REQUIRE(std::filesystem::exists(manifestPath));

	const std::string manifest = ReadFile(manifestPath);
	const std::string libraryPath = ManifestLibraryPath(manifest);
	REQUIRE(libraryPath == std::string{"./"} + pmon::lin::vlay::ses::kLibraryFileName);
	REQUIRE(libraryPath.contains('/'));
	REQUIRE(std::filesystem::exists(manifestPath.parent_path() / libraryPath));
}

TEST_CASE("packaged Vulkan layer manifest names the layer the session injects", "[unit][ci]")
{
	const std::filesystem::path manifestPath =
		std::filesystem::path(PMON_PRESENTMON_EXE).parent_path() / "vklayer" / "VkLayer_PresentMon.json";
	REQUIRE(std::filesystem::exists(manifestPath));

	const std::string manifest = ReadFile(manifestPath);
	const std::string key = "\"name\"";
	const std::size_t keyPos = manifest.find(key);
	REQUIRE(keyPos != std::string::npos);
	const std::string expected = std::string{"\""} + pmon::lin::vlay::ses::kLayerName + "\"";
	REQUIRE(manifest.find(expected, keyPos) != std::string::npos);
}

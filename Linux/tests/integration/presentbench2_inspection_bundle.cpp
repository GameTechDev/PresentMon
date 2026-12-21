// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureTestUtil.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

#ifndef PMON_PRESENTBENCH2_EXE
#define PMON_PRESENTBENCH2_EXE "presentbench2"
#endif

namespace {
using json = nlohmann::json;
using pmon::lin::test::HasGraphicalSession;
using pmon::lin::test::RunCaptureCommand;
using pmon::lin::test::ShellQuote;

/// Decoded RGBA8 PNG.
struct Image
{
	int width = 0;
	int height = 0;
	std::vector<uint8_t> rgba{};

	/// Byte `channel` of pixel (`x`, `y`).
	[[nodiscard]] uint8_t At(const int x, const int y, const int channel) const
	{
		return rgba[((std::size_t)y * (std::size_t)width + (std::size_t)x) * 4 + (std::size_t)channel];
	}
	/// True when pixel (`x`, `y`) differs from the same pixel of `other` in any color channel.
	[[nodiscard]] bool ColorDiffers(const Image& other, const int x, const int y) const
	{
		return At(x, y, 0) != other.At(x, y, 0) || At(x, y, 1) != other.At(x, y, 1) || At(x, y, 2) != other.At(x, y, 2);
	}
};

/// Pixel rectangle [x0, x1) x [y0, y1).
struct Rect
{
	int x0 = 0;
	int y0 = 0;
	int x1 = 0;
	int y1 = 0;

	[[nodiscard]] bool Contains(const int x, const int y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};

[[nodiscard]] Image LoadPng(const std::filesystem::path& path)
{
	Image image;
	int channels = 0;
	stbi_uc* pixels = stbi_load(path.c_str(), &image.width, &image.height, &channels, 4);
	REQUIRE(pixels != nullptr);
	image.rgba.assign(pixels, pixels + (std::size_t)image.width * (std::size_t)image.height * 4);
	stbi_image_free(pixels);
	return image;
}

[[nodiscard]] json ReadJson(const std::filesystem::path& path)
{
	std::ifstream file(path);
	REQUIRE(file);
	return json::parse(file);
}

/// Names of the entries directly inside `dir`.
[[nodiscard]] std::set<std::string> ListFiles(const std::filesystem::path& dir)
{
	std::set<std::string> names;
	for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir)) {
		names.insert(entry.path().filename().string());
	}
	return names;
}

/// Pixel rectangle of a ui-tree node's bounds, grown by `margin` and clipped to `image`.
[[nodiscard]] Rect NodeRect(const json& node, const Image& image, const int margin = 0)
{
	const json& bounds = node["bounds"];
	const auto x = bounds["x"].get<double>();
	const auto y = bounds["y"].get<double>();
	return Rect{
		.x0 = std::max(0, (int)std::floor(x) - margin),
		.y0 = std::max(0, (int)std::floor(y) - margin),
		.x1 = std::min(image.width, (int)std::ceil(x + bounds["width"].get<double>()) + margin),
		.y1 = std::min(image.height, (int)std::ceil(y + bounds["height"].get<double>()) + margin),
	};
}

/// True when `node` carries the `flag` token.
[[nodiscard]] bool HasFlag(const json& node, const std::string& flag)
{
	return std::ranges::find(node["flags"], json(flag)) != node["flags"].end();
}

/// The ui-tree node with `id`, or null.
[[nodiscard]] const json* FindNode(const json& tree, const std::string& id)
{
	const auto it = std::ranges::find_if(tree["nodes"], [&](const json& node) { return node["id"] == id; });
	return it != tree["nodes"].end() ? &*it : nullptr;
}

/// Checks the manifest of one dump bundle written with `prefix` against the inspection it reports; returns the
/// inspection block.
json CheckManifest(const std::filesystem::path& dir, const std::string& prefix,
				   const std::vector<std::string>& expectedFiles)
{
	const json manifest = ReadJson(dir / (prefix + "manifest.json"));
	INFO(manifest.dump(2));
	CHECK(manifest["schema"] == "pmon.dump");
	CHECK(manifest["schema_version"] == 1);
	CHECK(manifest["snapshot_id"].is_string());
	CHECK(manifest["build"]["identity"].is_string());
	CHECK(manifest["partial_failures"] == json::array());
	std::vector<std::string> files = manifest["files"].get<std::vector<std::string>>();
	std::vector<std::string> expected = expectedFiles;
	std::ranges::sort(files);
	std::ranges::sort(expected);
	CHECK(files == expected);
	for (const std::string& file : files) {
		CHECK(std::filesystem::is_regular_file(dir / file));
	}
	const json& inspection = manifest["inspection"];
	REQUIRE(inspection["armed"] == true);
	CHECK(inspection["pid"].is_number());
	CHECK(inspection["surface_id"].get<uint64_t>() > 0);
	CHECK(inspection["present_serial"].get<uint64_t>() > 0);
	REQUIRE(inspection["generation"].is_number());
	for (const json& section : inspection["sections"]) {
		CHECK(section["generation"] == inspection["generation"]);
		if (section.contains("file")) {
			CHECK(section["width"].get<uint32_t>() > 0);
			CHECK(section["height"].get<uint32_t>() > 0);
			CHECK(section["source_layout"].is_string());
			CHECK(std::filesystem::path(section["file"].get<std::string>()).parent_path() ==
				  std::filesystem::absolute(dir));
		}
	}
	return inspection;
}

/// Checks the UI tree document of one dump bundle against its inspection block; returns the tree.
json CheckUiTree(const std::filesystem::path& dir, const std::string& prefix, const json& inspection)
{
	const json tree = ReadJson(dir / (prefix + "ui-tree.json"));
	INFO(tree.dump(2));
	CHECK(tree["schema"] == "pmon.ui_tree");
	CHECK(tree["generation"] == inspection["generation"]);
	CHECK(tree["surface_id"] == inspection["surface_id"]);
	CHECK(tree["present_serial"] == inspection["present_serial"]);
	std::set<std::string> ids;
	for (const json& node : tree["nodes"]) {
		for (const char* key : {"id", "parent", "role", "label", "value", "units", "bounds", "flags", "generation",
								"surface_id", "present_serial"}) {
			CHECK(node.contains(key));
		}
		CHECK(node["generation"] == tree["generation"]);
		CHECK(node["surface_id"] == tree["surface_id"]);
		CHECK(node["present_serial"] == tree["present_serial"]);
		CHECK(ids.insert(node["id"].get<std::string>()).second);
	}
	return tree;
}
} // namespace

TEST_CASE("presentbench2 snapshot writes only the composed image under --enable-snapshot",
		  "[integration][presentbench2][wayland][snapshot][inspection]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PMON_PRESENTBENCH2_EXE));
	const std::filesystem::path stem =
		std::filesystem::current_path() / ("presentbench2-snapshot-" + std::to_string((uint32_t)getpid()));
	const std::filesystem::path snapshotDir = stem.string() + "_snapshot";
	const std::filesystem::path refusedDir = stem.string() + "_refused";
	const std::filesystem::path failuresFile = stem.string() + "_failures.txt";
	std::error_code ec;
	for (const std::filesystem::path& path : {snapshotDir, refusedDir, failuresFile}) {
		std::filesystem::remove_all(path, ec);
	}

	// The snapshot must answer with composed.png alone. Dump must be refused without --agent-mode and write nothing.
	// A trailing slash makes --outname a directory, so the file names carry no prefix.
	const std::string presentmon = ShellQuote(PMON_PRESENTMON_EXE);
	const std::string failures = ShellQuote(failuresFile.string());
	const std::string script =
		ShellQuote(PMON_PRESENTBENCH2_EXE) +
		" --wsi wayland --width 640 --height 400 --frame-sleep 8 --vk-mode fifo --duration-s 14 & sleep 4; " +
		presentmon + " snapshot --outname " + ShellQuote(snapshotDir.string() + "/") + " || echo snapshot >> " +
		failures + "; if " + presentmon + " dump --composed --outname " + ShellQuote(refusedDir.string() + "/") +
		" 2>/dev/null; then echo dump-accepted >> " + failures + "; fi; wait";
	const auto run = RunCaptureCommand(
		{PMON_PRESENTMON_EXE, "--enable-snapshot", "--outname", stem.string(), "--", "/bin/sh", "-c", script});
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);
	REQUIRE_FALSE(std::filesystem::exists(failuresFile));

	CHECK(ListFiles(snapshotDir) == std::set<std::string>{"composed.png"});
	const Image composed = LoadPng(snapshotDir / "composed.png");
	CHECK(composed.width > 0);
	CHECK(composed.height > 0);
	CHECK((!std::filesystem::exists(refusedDir) || ListFiles(refusedDir).empty()));

	std::filesystem::remove_all(snapshotDir, ec);
	std::filesystem::remove_all(refusedDir, ec);
}

TEST_CASE("presentbench2 dump --all bundles the UI tree, metrics, and surfaces of one present",
		  "[integration][presentbench2][wayland][overlay][agent][inspection]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PMON_PRESENTBENCH2_EXE));
	const std::filesystem::path stem =
		std::filesystem::current_path() / ("presentbench2-inspection-" + std::to_string((uint32_t)getpid()));
	const std::filesystem::path bundleDir = stem.string() + "_dump";
	const std::filesystem::path failuresFile = stem.string() + "_failures.txt";
	std::error_code ec;
	for (const std::filesystem::path& path : {bundleDir, failuresFile}) {
		std::filesystem::remove_all(path, ec);
	}

	// One dump --all captures every semantic and pixel artifact from the same present. --outname `run` yields the
	// prefix `run_` on every file name, so the unprefixed names must not exist.
	const std::string prefix = "run_";
	const std::string presentmon = ShellQuote(PMON_PRESENTMON_EXE);
	const std::string failures = ShellQuote(failuresFile.string());
	const std::string script =
		ShellQuote(PMON_PRESENTBENCH2_EXE) +
		" --wsi wayland --width 640 --height 400 --frame-sleep 8 --vk-mode fifo --duration-s 14 & sleep 4; " +
		presentmon + " dump -a --outname " + ShellQuote((bundleDir / "run").string()) + " || echo dump >> " + failures +
		"; wait";
	const auto run = RunCaptureCommand(
		{PMON_PRESENTMON_EXE, "--overlay", "--agent-mode", "--outname", stem.string(), "--", "/bin/sh", "-c", script});
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);
	REQUIRE_FALSE(std::filesystem::exists(failuresFile));

	// Visible bundle: every section of one present, nothing missing.
	const json visible = CheckManifest(
		bundleDir, prefix,
		{"run_ui-tree.json", "run_metrics.json", "run_swapchain.png", "run_overlay.png", "run_composed.png"});
	CHECK(visible["generation"] == 0);
	REQUIRE(visible["sections"].size() == 5);
	CHECK_FALSE(std::filesystem::exists(bundleDir / "manifest.json"));
	CHECK_FALSE(std::filesystem::exists(bundleDir / "composed.png"));
	const json tree = CheckUiTree(bundleDir, prefix, visible);
	for (const char* id :
		 {"overlay.root", "overlay.main", "overlay.title", "overlay.frame_time", "overlay.fps", "overlay.gpu_util",
		  "overlay.gpu_temp", "overlay.cpu_util", "overlay.cpu_temp", "overlay.frame_time_plot"}) {
		const json* node = FindNode(tree, id);
		REQUIRE(node != nullptr);
		CHECK(HasFlag(*node, "visible"));
	}
	for (const json& section : visible["sections"]) {
		if (section["section"] == "overlay") {
			CHECK(section["augmented"] == true);
		}
	}

	// Readout values are the overlay series of the same frame, rounded to the displayed precision.
	const json metrics = ReadJson(bundleDir / (prefix + "metrics.json"));
	INFO(metrics.dump(2));
	CHECK(metrics["recorder"]["locked_pid"] == visible["pid"]);
	CHECK(metrics["overlay"]["schema"] == "pmon.overlay_metrics");
	CHECK(metrics["overlay"]["rendered_present_serial"] == visible["present_serial"]);
	CHECK(metrics["overlay"]["rendered_generation"] == visible["generation"]);
	CHECK(metrics["overlay"].contains("series"));
	CHECK(metrics["overlay"]["series_counters"]["points_applied"].get<uint64_t>() > 0);
	for (const json& series : metrics["overlay"]["series"]) {
		if (series["role"].get<std::string>() != "readout") {
			continue;
		}
		const json* node = FindNode(tree, "overlay." + series["token"].get<std::string>());
		REQUIRE(node != nullptr);
		const std::string value = (*node)["value"].get<std::string>();
		if (series["newest"].is_null()) {
			CHECK(value == "NA");
			continue;
		}
		const std::size_t dot = value.find('.');
		const int decimals = dot == std::string::npos ? 0 : (int)(value.size() - dot - 1);
		CHECK(std::abs(std::stod(value) - series["newest"].get<double>()) <= 0.5 * std::pow(10.0, -decimals) + 1e-6);
	}

	// Pixels: semantic bounds sit on drawn overlay pixels, nothing is drawn outside the panel, and the composed
	// image differs from the swapchain only where the overlay is.
	const Image swapchain = LoadPng(bundleDir / (prefix + "swapchain.png"));
	const Image overlay = LoadPng(bundleDir / (prefix + "overlay.png"));
	const Image composed = LoadPng(bundleDir / (prefix + "composed.png"));
	REQUIRE(overlay.width == swapchain.width);
	REQUIRE(overlay.height == swapchain.height);
	REQUIRE(composed.width == swapchain.width);
	REQUIRE(composed.height == swapchain.height);
	for (const json& node : tree["nodes"]) {
		const Rect rect = NodeRect(node, overlay);
		if (!HasFlag(node, "visible") || rect.x1 <= rect.x0 || rect.y1 <= rect.y0) {
			continue;
		}
		std::size_t drawn = 0;
		for (int y = rect.y0; y < rect.y1; ++y) {
			for (int x = rect.x0; x < rect.x1; ++x) {
				drawn += overlay.At(x, y, 3) != 0 ? 1 : 0;
			}
		}
		INFO("node " << node["id"]);
		CHECK(drawn * 2 >= (std::size_t)(rect.x1 - rect.x0) * (std::size_t)(rect.y1 - rect.y0));
	}
	// ImGui windows have rounded, anti-aliased edges and a border just outside their content rectangle.
	const Rect panel = NodeRect(*FindNode(tree, "overlay.main"), overlay, 2);
	std::size_t drawnOutside = 0;
	std::size_t changedOutside = 0;
	std::size_t changedInside = 0;
	for (int y = 0; y < swapchain.height; ++y) {
		for (int x = 0; x < swapchain.width; ++x) {
			const bool changed = composed.ColorDiffers(swapchain, x, y);
			if (panel.Contains(x, y)) {
				changedInside += changed ? 1 : 0;
				continue;
			}
			drawnOutside += overlay.At(x, y, 3) != 0 ? 1 : 0;
			changedOutside += changed ? 1 : 0;
		}
	}
	CHECK(drawnOutside == 0);
	CHECK(changedOutside == 0);
	CHECK(changedInside > 0);

	std::filesystem::remove_all(bundleDir, ec);
}

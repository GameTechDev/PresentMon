// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/scene/CubeScene.h>

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <vector>

TEST_CASE("presentbench2 cube mesh bounds and normals", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto& verts = pb2::CubeVertices();
	const auto& indices = pb2::CubeIndices();
	REQUIRE(verts.size() == pb2::kCubeVertexCount);
	REQUIRE(indices.size() == pb2::kCubeIndexCount);
	for (const uint16_t idx : indices) {
		REQUIRE(idx < pb2::kCubeVertexCount);
	}
	for (const auto& v : verts) {
		const float len = std::sqrt(v.normal[0] * v.normal[0] + v.normal[1] * v.normal[1] + v.normal[2] * v.normal[2]);
		REQUIRE(std::abs(len - 1.f) < 1e-5f);
	}
}

TEST_CASE("presentbench2 frame constants finite and vulkan y flip", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto c = pb2::BuildFrameConstants(1.25f, 1280, 720, false);
	for (int i = 0; i < 16; ++i) {
		REQUIRE(std::isfinite(c.worldViewProj[i]));
		REQUIRE(std::isfinite(c.world[i]));
	}
	REQUIRE(c.ambientColor[3] > 0.f);
	const auto d3d = pb2::BuildFrameConstants(0.f, 1280, 720, false);
	const auto vk = pb2::BuildFrameConstants(0.f, 1280, 720, true);
	REQUIRE(d3d.worldViewProj[5] != vk.worldViewProj[5]);
}

namespace {
// View-space coordinates of a world point under the scene camera (column-major view matrix).
struct ViewPoint
{
	float x;
	float y;
	float z;
};

ViewPoint ToView(const pmon::lin::pb2::Mat4& view, const pmon::lin::pb2::CubePlacement& p)
{
	const auto& m = view.m;
	return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
			m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}

// Number of points whose value falls into each of `bins` equal slices of [lo, hi).
std::vector<int> CountInBins(const std::vector<float>& values, float lo, float hi, uint32_t bins)
{
	std::vector<int> counts(bins, 0);
	for (const float v : values) {
		const auto bin = (uint32_t)((v - lo) / (hi - lo) * (float)bins);
		REQUIRE(bin < bins);
		++counts[bin];
	}
	return counts;
}
} // namespace

TEST_CASE("presentbench2 single cube placement is at the origin", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto placements = pb2::BuildCubePlacements(1u, 16.f / 9.f, 0x5EEDu);
	REQUIRE(placements.size() == 1u);
	REQUIRE(placements[0].x == 0.f);
	REQUIRE(placements[0].y == 0.f);
	REQUIRE(placements[0].z == 0.f);
	REQUIRE(placements[0].rotPhaseX == 0.f);
	REQUIRE(placements[0].rotPhaseY == 0.f);
	REQUIRE(placements[0].rotPhaseZ == 0.f);
	REQUIRE(placements[0].rotSpeedScale == 1.f);
}

TEST_CASE("presentbench2 cube placements lie inside the view frustum", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr uint32_t kCount = 64;
	const float aspect = 16.f / 9.f;
	const auto placements = pb2::BuildCubePlacements(kCount, aspect, 0x5EEDu);
	REQUIRE(placements.size() == kCount);

	const pb2::Mat4 view = pb2::BuildCamera(1600, 900, false).view;
	const float tanHalfY = std::tan(pb2::kCameraFovYDegrees * 0.5f * (3.14159265f / 180.f));
	const float tanHalfX = tanHalfY * aspect;
	for (const auto& p : placements) {
		const ViewPoint v = ToView(view, p);
		REQUIRE(v.z >= pb2::kCubePlacementNearDistance * 0.999f);
		REQUIRE(v.z <= pb2::kCubePlacementFarDistance * 1.001f);
		REQUIRE(std::abs(v.x) <= v.z * tanHalfX * 1.001f);
		REQUIRE(std::abs(v.y) <= v.z * tanHalfY * 1.001f);
	}
}

TEST_CASE("presentbench2 cube placements are evenly spread across the frustum", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr uint32_t kCount = 64;
	constexpr uint32_t kBins = 8;
	const float aspect = 16.f / 9.f;
	const auto placements = pb2::BuildCubePlacements(kCount, aspect, 0x5EEDu);

	const pb2::Mat4 view = pb2::BuildCamera(1600, 900, false).view;
	const float tanHalfY = std::tan(pb2::kCameraFovYDegrees * 0.5f * (3.14159265f / 180.f));
	const float tanHalfX = tanHalfY * aspect;
	std::vector<float> ndcX;
	std::vector<float> ndcY;
	std::vector<float> depth;
	for (const auto& p : placements) {
		const ViewPoint v = ToView(view, p);
		ndcX.push_back(v.x / (v.z * tanHalfX));
		ndcY.push_back(v.y / (v.z * tanHalfY));
		depth.push_back(v.z);
	}

	// Latin stratification: each slice holds exactly count / bins cubes, allowing one for float rounding at a boundary.
	const int expected = (int)(kCount / kBins);
	for (const int c : CountInBins(ndcX, -1.f, 1.f, kBins)) {
		REQUIRE(std::abs(c - expected) <= 1);
	}
	for (const int c : CountInBins(ndcY, -1.f, 1.f, kBins)) {
		REQUIRE(std::abs(c - expected) <= 1);
	}
	// Depth is stratified by volume, so the near and far halves of the volume hold equal shares.
	const float nearCube =
		pb2::kCubePlacementNearDistance * pb2::kCubePlacementNearDistance * pb2::kCubePlacementNearDistance;
	const float farCube =
		pb2::kCubePlacementFarDistance * pb2::kCubePlacementFarDistance * pb2::kCubePlacementFarDistance;
	const float volumeMedianDepth = std::cbrt(0.5f * (nearCube + farCube));
	int nearHalf = 0;
	for (const float d : depth) {
		nearHalf += d < volumeMedianDepth ? 1 : 0;
	}
	REQUIRE(std::abs(nearHalf - (int)kCount / 2) <= 1);
}

TEST_CASE("presentbench2 cube placements are seeded and reproducible", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto first = pb2::BuildCubePlacements(32u, 1.f, 0x5EEDu);
	const auto again = pb2::BuildCubePlacements(32u, 1.f, 0x5EEDu);
	const auto other = pb2::BuildCubePlacements(32u, 1.f, 0x1234u);
	REQUIRE(first.size() == again.size());
	bool differs = false;
	for (size_t i = 0; i < first.size(); ++i) {
		REQUIRE(first[i].x == again[i].x);
		REQUIRE(first[i].y == again[i].y);
		REQUIRE(first[i].z == again[i].z);
		REQUIRE(first[i].rotPhaseX == again[i].rotPhaseX);
		REQUIRE(first[i].rotPhaseY == again[i].rotPhaseY);
		REQUIRE(first[i].rotPhaseZ == again[i].rotPhaseZ);
		REQUIRE(first[i].rotSpeedScale == again[i].rotSpeedScale);
		differs = differs || first[i].x != other[i].x || first[i].y != other[i].y;
	}
	REQUIRE(differs);
}

TEST_CASE("presentbench2 each cube has its own rotation", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto placements = pb2::BuildCubePlacements(32u, 16.f / 9.f, 0x5EEDu);
	int distinctPhases = 0;
	for (size_t i = 0; i < placements.size(); ++i) {
		const auto& p = placements[i];
		REQUIRE(p.rotPhaseX >= 0.f);
		REQUIRE(p.rotPhaseX < 2.f * 3.14159265f);
		REQUIRE(p.rotSpeedScale >= 0.5f);
		REQUIRE(p.rotSpeedScale <= 1.5f);
		if (i > 0 && p.rotPhaseX != placements[i - 1].rotPhaseX) {
			++distinctPhases;
		}
	}
	REQUIRE(distinctPhases > 0);
	// Same offset, different starting angle or speed: the rotation part of the world matrix (columns 0 to 2) differs.
	const pb2::CameraMatrices camera = pb2::BuildCamera(1280, 720, false);
	pb2::CubePlacement base{};
	pb2::CubePlacement phased{};
	phased.rotPhaseX = 1.f;
	pb2::CubePlacement faster{};
	faster.rotSpeedScale = 1.5f;
	const auto baseC = pb2::BuildCubeConstants(1.f, camera, base);
	const auto phasedC = pb2::BuildCubeConstants(1.f, camera, phased);
	const auto fasterC = pb2::BuildCubeConstants(1.f, camera, faster);
	bool phaseDiffers = false;
	bool speedDiffers = false;
	for (int k = 0; k < 12; ++k) {
		phaseDiffers = phaseDiffers || baseC.world[k] != phasedC.world[k];
		speedDiffers = speedDiffers || baseC.world[k] != fasterC.world[k];
	}
	REQUIRE(phaseDiffers);
	REQUIRE(speedDiffers);
}

TEST_CASE("presentbench2 zero offset cube constants match the single cube path", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const pb2::CameraMatrices camera = pb2::BuildCamera(1280, 720, true);
	const auto single = pb2::BuildFrameConstants(0.75f, 1280, 720, true);
	const auto viaCube = pb2::BuildCubeConstants(0.75f, camera, pb2::CubePlacement{});
	for (int i = 0; i < 16; ++i) {
		REQUIRE(single.worldViewProj[i] == viaCube.worldViewProj[i]);
		REQUIRE(single.world[i] == viaCube.world[i]);
	}

	const pb2::CubePlacement moved{1.5f, -0.25f, 3.f};
	const auto shifted = pb2::BuildCubeConstants(0.75f, camera, moved);
	REQUIRE(shifted.world[12] == moved.x);
	REQUIRE(shifted.world[13] == moved.y);
	REQUIRE(shifted.world[14] == moved.z);
}

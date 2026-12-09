// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/scene/CubeScene.h>

#include <catch2/catch_test_macros.hpp>
#include <cmath>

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

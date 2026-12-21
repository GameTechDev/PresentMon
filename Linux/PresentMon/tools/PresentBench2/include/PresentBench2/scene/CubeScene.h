// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace pmon::lin::pb2 {
/// Interleaved position + normal cube vertex.
struct CubeVertex
{
	float position[3];
	float normal[3];
};

/// GPU-aligned frame constants (std140 UBO).
struct alignas(16) FrameConstants
{
	float worldViewProj[16];
	float world[16];
	float cameraPos[3];
	float _pad0;
	float materialColor[4];
	float ambientColor[4];
	float light0Pos[4];
	float light0Color[4];
	float light1Pos[4];
	float light1Color[4];
};
static_assert(sizeof(FrameConstants) == 240, "FrameConstants size must match shader packing");
static_assert(alignof(FrameConstants) == 16, "FrameConstants must be 16-byte aligned");

/// Column-major 4x4 matrix.
struct Mat4
{
	float m[16]{};
};

constexpr uint32_t kCubeVertexCount = 24;
constexpr uint32_t kCubeIndexCount = 36;
constexpr float kCubeHalfExtent = 0.55f;
constexpr float kRotXRadPerSec = 0.55f;
constexpr float kRotYRadPerSec = 0.95f;
constexpr float kRotZRadPerSec = 0.35f;
constexpr float kClearR = 0.045f;
constexpr float kClearG = 0.050f;
constexpr float kClearB = 0.065f;

[[nodiscard]] const std::array<CubeVertex, kCubeVertexCount>& CubeVertices();
[[nodiscard]] const std::array<uint16_t, kCubeIndexCount>& CubeIndices();

[[nodiscard]] Mat4 MatIdentity();
[[nodiscard]] Mat4 MatMultiply(const Mat4& a, const Mat4& b);
[[nodiscard]] Mat4 MatScale(float s);
[[nodiscard]] Mat4 MatRotateX(float radians);
[[nodiscard]] Mat4 MatRotateY(float radians);
[[nodiscard]] Mat4 MatRotateZ(float radians);
[[nodiscard]] Mat4 MatLookAtLh(float eyeX, float eyeY, float eyeZ, float atX, float atY, float atZ, float upX,
							   float upY, float upZ);
[[nodiscard]] Mat4 MatPerspectiveFovLh(float fovYRadians, float aspect, float nearZ, float farZ);
[[nodiscard]] Mat4 MatPerspectiveFovLhVulkan(float fovYRadians, float aspect, float nearZ, float farZ);

struct CameraMatrices
{
	Mat4 view;
	Mat4 projection;
	float eyeX = 0.f;
	float eyeY = 0.35f;
	float eyeZ = -2.55f;
};

/// Vertical field of view of the scene camera in degrees.
constexpr float kCameraFovYDegrees = 50.f;
/// Nearest and farthest distance from the camera eye at which multi-cube placements may land.
constexpr float kCubePlacementNearDistance = 2.f;
constexpr float kCubePlacementFarDistance = 8.f;

/// World-space offset and own rotation of one cube; the offset is applied after the cube's rotation and scale.
struct CubePlacement
{
	/// World-space offset along x, y, and z.
	float x = 0.f;
	float y = 0.f;
	float z = 0.f;
	/// Starting angle in radians added to the rotation about x, y, and z.
	float rotPhaseX = 0.f;
	float rotPhaseY = 0.f;
	float rotPhaseZ = 0.f;
	/// Multiplier on the shared rotation rate for this cube.
	float rotSpeedScale = 1.f;
};

[[nodiscard]] CameraMatrices BuildCamera(uint32_t width, uint32_t height, bool flipYForVulkan = false);
[[nodiscard]] FrameConstants BuildFrameConstants(float sceneTimeSec, uint32_t width, uint32_t height,
												 bool flipYForVulkan = false);

/// Places `count` cubes inside the camera frustum. One cube sits at the origin. More cubes use a seeded Latin
/// hypercube over screen x, screen y, and depth (depth stratified by volume), so every horizontal and vertical
/// band of the view and every depth slab holds the same number of cubes, while the exact positions look random.
/// The same `count`, `aspect`, and `seed` always produce the same placements.
[[nodiscard]] std::vector<CubePlacement> BuildCubePlacements(uint32_t count, float aspect, uint32_t seed);

/// Frame constants of one cube at `placement`, rendered with an already-built camera.
[[nodiscard]] FrameConstants BuildCubeConstants(float sceneTimeSec, const CameraMatrices& camera,
												const CubePlacement& placement);
} // namespace pmon::lin::pb2

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::pb2::shaders {
// GLSL sources for the Vulkan path. Checked-in SPIR-V lives in
// CubeShadersSpirv.h; regenerate with:
//   python3 scripts/generate-presentbench2-spirv.py
inline constexpr const char* kGlslVert = R"(#version 450
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;

layout(set = 0, binding = 0, std140) uniform FrameConstants {
	mat4 worldViewProj;
	mat4 world;
	vec4 cameraPos;
	vec4 materialColor;
	vec4 ambientColor;
	vec4 light0Pos;
	vec4 light0Color;
	vec4 light1Pos;
	vec4 light1Color;
} ubo;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vWorldNormal;

void main() {
	vec4 pos = vec4(inPosition, 1.0);
	gl_Position = ubo.worldViewProj * pos;
	vWorldPos = (ubo.world * pos).xyz;
	vWorldNormal = normalize(mat3(ubo.world) * inNormal);
}
)";

inline constexpr const char* kGlslFrag = R"(#version 450
layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0, std140) uniform FrameConstants {
	mat4 worldViewProj;
	mat4 world;
	vec4 cameraPos;
	vec4 materialColor;
	vec4 ambientColor;
	vec4 light0Pos;
	vec4 light0Color;
	vec4 light1Pos;
	vec4 light1Color;
} ubo;

layout(push_constant) uniform PushConstants {
	uint gpuLoad;
} pc;

vec3 ShadePoint(vec3 worldPos, vec3 N, vec3 lightPos, vec4 lightColor) {
	vec3 L = lightPos - worldPos;
	float dist = length(L);
	L = L / max(dist, 1e-4);
	float ndotl = max(dot(N, L), 0.0);
	float atten = 1.0 / (1.0 + 0.08 * dist + 0.02 * dist * dist);
	return lightColor.rgb * lightColor.a * ndotl * atten;
}

void main() {
	vec3 N = normalize(vWorldNormal);
	vec3 ambient = ubo.ambientColor.rgb * ubo.ambientColor.a;
	vec3 lit = ambient;
	lit += ShadePoint(vWorldPos, N, ubo.light0Pos.xyz, ubo.light0Color);
	lit += ShadePoint(vWorldPos, N, ubo.light1Pos.xyz, ubo.light1Color);
	float busy = 0.0;
	for (uint i = 0u; i < pc.gpuLoad; ++i) {
		busy += fract(sin(float(i) * 12.9898 + vWorldPos.x) * 43758.5453);
	}
	lit += vec3(busy * 1e-7);
	outColor = vec4(ubo.materialColor.rgb * lit, ubo.materialColor.a);
}
)";
} // namespace pmon::lin::pb2::shaders

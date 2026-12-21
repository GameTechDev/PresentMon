// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

// Overlay ImDrawData shaders. The vertex shader follows the Dear ImGui Vulkan backend (MIT, see
// THIRD_PARTY.txt). The fragment shader samples the R8 font atlas as coverage and linearizes ImGui's
// sRGB-authored vertex colors when the swapchain format is *_SRGB.
// Checked-in SPIR-V lives in OverlayShadersSpirv.h; regenerate with:
//   python3 scripts/generate-presentbench2-spirv.py
//     --input PresentMon/libs/Overlay/module/vulkan/OverlayShaders.h
//     --output PresentMon/libs/Overlay/module/vulkan/OverlayShadersSpirv.h
//     --namespace pmon::lin::ovl::vk::shaders
//     --description 'PresentMon overlay ImDrawData shaders'
namespace pmon::lin::ovl::vk::shaders {
inline constexpr const char* kGlslVert = R"(#version 450 core
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(push_constant) uniform VertexConstants {
	vec2 scale;
	vec2 translate;
} pc;

out gl_PerVertex {
	vec4 gl_Position;
};

layout(location = 0) out struct {
	vec4 color;
	vec2 uv;
} outFrag;

void main()
{
	outFrag.color = inColor;
	outFrag.uv = inUv;
	gl_Position = vec4(inPos * pc.scale + pc.translate, 0.0, 1.0);
}
)";

inline constexpr const char* kGlslFrag = R"(#version 450 core
layout(push_constant) uniform FragmentConstants {
	layout(offset = 16) uint linearizeColor;
} pc;

layout(set = 0, binding = 0) uniform sampler2D fontAtlas;

layout(location = 0) in struct {
	vec4 color;
	vec2 uv;
} inFrag;

layout(location = 0) out vec4 outColor;

vec3 SrgbToLinear(vec3 c)
{
	return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}

void main()
{
	vec3 rgb = pc.linearizeColor != 0u ? SrgbToLinear(inFrag.color.rgb) : inFrag.color.rgb;
	outColor = vec4(rgb, inFrag.color.a * texture(fontAtlas, inFrag.uv).r);
}
)";
} // namespace pmon::lin::ovl::vk::shaders

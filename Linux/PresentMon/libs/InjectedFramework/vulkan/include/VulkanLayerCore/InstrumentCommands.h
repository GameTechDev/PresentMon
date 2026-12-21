// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vulkan_core.h>

namespace pmon::lin::vlay {
/// True when an instrument handler may record the command-buffer command `Member` (see InstrumentContext::Insert in
/// Observe.h). The default is false. Rule for the specializations below: only commands that write into module-owned
/// query pools or buffers, or that add debug annotations. Never draws, dispatches, copies, barriers, binds or state
/// setters, because those change what the application's own commands see. Adding a command is one reviewed line.
template <auto Member>
inline constexpr bool kInstrumentCommand = false;

// Timestamps and queries into module-owned query pools.
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdWriteTimestamp> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdWriteTimestamp2> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdResetQueryPool> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdBeginQuery> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdEndQuery> = true;
// Debug annotations (labels) that change no state.
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdBeginDebugUtilsLabelEXT> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdEndDebugUtilsLabelEXT> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdInsertDebugUtilsLabelEXT> = true;
// Buffer markers into module-owned buffers.
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdWriteBufferMarkerAMD> = true;
template <>
inline constexpr bool kInstrumentCommand<&VkuDeviceDispatchTable::CmdWriteBufferMarker2AMD> = true;
} // namespace pmon::lin::vlay

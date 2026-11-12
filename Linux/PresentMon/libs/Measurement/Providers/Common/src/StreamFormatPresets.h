// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamValueFormat.h>

namespace pmon::lin::pcom::fmt {
inline constexpr pmon::lin::msr::StreamValueFormat kDefaultFloat = {.kind = pmon::lin::msr::ValueKind::Float,
																	.places = 3};

inline constexpr pmon::lin::msr::StreamValueFormat kPercentFloat = {
	.kind = pmon::lin::msr::ValueKind::Float, .places = 2, .unit = pmon::lin::msr::PhysicalUnit::Percent};

inline constexpr pmon::lin::msr::StreamValueFormat kPowerWatt = {
	.kind = pmon::lin::msr::ValueKind::Float, .places = 2, .unit = pmon::lin::msr::PhysicalUnit::Watt};

inline constexpr pmon::lin::msr::StreamValueFormat kTempCelsius = {
	.kind = pmon::lin::msr::ValueKind::Float, .places = 1, .unit = pmon::lin::msr::PhysicalUnit::DegreeCelsius};

inline constexpr pmon::lin::msr::StreamValueFormat kFrequencyMegaHertz = {
	.kind = pmon::lin::msr::ValueKind::Float,
	.places = 1,
	.unit = pmon::lin::msr::PhysicalUnit::Hertz,
	.exportScale = {.prefix = pmon::lin::msr::ScalePrefix::Mega},
	.displayScale = {.prefix = pmon::lin::msr::ScalePrefix::Mega}};

/// CPU frequency exported in GHz for Windows PresentMon 2.3.1 CSV compatibility.
inline constexpr pmon::lin::msr::StreamValueFormat kFrequencyGigaHertz = {
	.kind = pmon::lin::msr::ValueKind::Float,
	.places = 3,
	.unit = pmon::lin::msr::PhysicalUnit::Hertz,
	.exportScale = {.prefix = pmon::lin::msr::ScalePrefix::Giga},
	.displayScale = {.prefix = pmon::lin::msr::ScalePrefix::Giga}};

inline constexpr pmon::lin::msr::StreamValueFormat kBytesExportGibi = {
	.kind = pmon::lin::msr::ValueKind::Float,
	.places = 3,
	.unit = pmon::lin::msr::PhysicalUnit::Byte,
	.exportScale = {.prefix = pmon::lin::msr::ScalePrefix::Gibi},
	.displayScale = {.prefix = pmon::lin::msr::ScalePrefix::Gibi}};

/// Byte counts exported as raw integers (Windows GPUMemUsed / GPUMemTotalSize).
inline constexpr pmon::lin::msr::StreamValueFormat kBytesExportInteger = {
	.kind = pmon::lin::msr::ValueKind::Integer,
	.places = 0,
	.unit = pmon::lin::msr::PhysicalUnit::Byte,
	.exportScale = {.prefix = pmon::lin::msr::ScalePrefix::None},
	.displayScale = {.prefix = pmon::lin::msr::ScalePrefix::None}};

/// Session-relative wall time in seconds with microsecond CSV precision (Windows TimeInSeconds).
inline constexpr pmon::lin::msr::StreamValueFormat kSessionRelativeSecondsFloat = {
	.kind = pmon::lin::msr::ValueKind::Float,
	.places = 6,
	.unit = pmon::lin::msr::PhysicalUnit::Second,
	.exportScale = {.prefix = pmon::lin::msr::ScalePrefix::None},
	.displayScale = {.prefix = pmon::lin::msr::ScalePrefix::None},
	.sessionRelativeTime = true};
inline constexpr pmon::lin::msr::StreamValueFormat kEpochSecondInteger = {
	.kind = pmon::lin::msr::ValueKind::Integer, .places = 0, .unit = pmon::lin::msr::PhysicalUnit::Second};

inline constexpr pmon::lin::msr::StreamValueFormat kCountInteger = {
	.kind = pmon::lin::msr::ValueKind::Integer, .places = 0, .unit = pmon::lin::msr::PhysicalUnit::Count};

inline constexpr pmon::lin::msr::StreamValueFormat kOpaqueIdInteger = {
	.kind = pmon::lin::msr::ValueKind::Integer, .places = 0, .unit = pmon::lin::msr::PhysicalUnit::OpaqueIdentifier};

inline constexpr pmon::lin::msr::StreamValueFormat kString = {.kind = pmon::lin::msr::ValueKind::String, .places = 0};

inline constexpr pmon::lin::msr::StreamValueFormat kHexHandle = {.kind = pmon::lin::msr::ValueKind::Hex, .places = 0};

inline constexpr pmon::lin::msr::StreamValueFormat kMillisecondsFloat = {
	.kind = pmon::lin::msr::ValueKind::Float,
	.places = 3,
	.unit = pmon::lin::msr::PhysicalUnit::Second,
	.exportScale = {.prefix = pmon::lin::msr::ScalePrefix::Milli},
	.displayScale = {.prefix = pmon::lin::msr::ScalePrefix::Milli}};

inline constexpr pmon::lin::msr::StreamValueFormat kFramesPerSecondFloat = {
	.kind = pmon::lin::msr::ValueKind::Float, .places = 2, .unit = pmon::lin::msr::PhysicalUnit::Frame};
} // namespace pmon::lin::pcom::fmt

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>

namespace pmon::lin::ses {
/// Steam segment filename inputs (independent of frame CSV packages).
struct SteamCaptureNamingInput
{
	std::string steamAppName;
};

/// Compact local timestamp for capture filenames (`YYYYMMDDHHMMSS`).
[[nodiscard]] std::string FormatCaptureTimestampYmdHms(
	std::chrono::system_clock::time_point timePoint = std::chrono::system_clock::now());

/// Filesystem-safe stem fragment (spaces and invalid path chars normalized).
[[nodiscard]] std::string SanitizeCaptureFileStem(std::string stem);

/// `{steamAppName}_{timestamp}` or `steam_{timestamp}` when the Steam title is unknown.
[[nodiscard]] std::string ResolveSteamCaptureFileStem(const SteamCaptureNamingInput& input,
													  std::string_view timestampYmdHms);

/// Output directory from `--outname` (or cwd) plus {@link ResolveSteamCaptureFileStem}.
[[nodiscard]] std::filesystem::path ResolveSteamCaptureOutputBase(const std::filesystem::path& outNameArg,
																  const SteamCaptureNamingInput& input,
																  std::string_view timestampYmdHms);
} // namespace pmon::lin::ses

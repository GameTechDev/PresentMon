// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/log/LogFormat.h>

#include <string>

namespace pmon::lin::util::log {
/// Installs the process-wide default spdlog logger at `destination` using `formatToken` (`text` or `jsonl`).
/// Destination accepts `stderr`, a file path, or a disabled token such as `off`.
/// `tag` is the text-line tag (`kPmonTag` by default); a non-PMON tag also names the JSONL component (lowercase).
void InitSpdlog(const std::string& destination, const std::string& formatToken, const std::string& tag = kPmonTag);

/// Sets spdlog level from a token string; unknown values log a warning and fall back to info.
void ApplySpdlogLevel(const std::string& token);
} // namespace pmon::lin::util::log

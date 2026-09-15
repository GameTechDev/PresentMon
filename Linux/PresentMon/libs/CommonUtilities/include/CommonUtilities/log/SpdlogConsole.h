// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::util::log {
/// Installs the process-wide default spdlog logger on stderr (PMON tag, shared console pattern).
void InitSpdlogConsole();

/// Sets spdlog level from a token string; unknown values log a warning and fall back to info.
void ApplySpdlogLevel(const std::string& token);
} // namespace pmon::lin::util::log

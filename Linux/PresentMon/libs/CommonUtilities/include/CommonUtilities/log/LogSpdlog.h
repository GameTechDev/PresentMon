// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/log/LogLevel.h>

#include <spdlog/common.h>
#include <spdlog/logger.h>

namespace pmon::lin::util::log {
/// Converts PMON log levels to spdlog's enum.
[[nodiscard]] spdlog::level::level_enum ToSpdlogLevel(Level level);

/// Updates an isolated logger's minimum level without touching the default logger.
void SetSpdlogLevel(spdlog::logger& logger, Level level);
} // namespace pmon::lin::util::log

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/log/LogLevel.h>

#include <format>
#include <string>

namespace pmon::lin::vlay {
/// Writes one formatted log line to the layer's isolated-env logger sink.
void WriteFormattedLine(pmon::lin::util::log::Level level, const std::string& message);

/// Formats and writes one layer log line at the given level.
template <typename... Args>
void Log(pmon::lin::util::log::Level level, std::format_string<Args...> fmt, Args&&... args)
{
	WriteFormattedLine(level, std::format(fmt, std::forward<Args>(args)...));
}
} // namespace pmon::lin::vlay

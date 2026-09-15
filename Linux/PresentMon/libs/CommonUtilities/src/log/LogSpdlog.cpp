// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CommonUtilities/log/LogLevel.h"
#include "spdlog/common.h"
#include "spdlog/logger.h"
#include <CommonUtilities/log/LogSpdlog.h>

#include <utility>

namespace pmon::lin::util::log {
spdlog::level::level_enum ToSpdlogLevel(const Level level)
{
	switch (level) {
	case Level::Trace:
		return spdlog::level::trace;
	case Level::Debug:
		return spdlog::level::debug;
	case Level::Info:
		return spdlog::level::info;
	case Level::Warn:
		return spdlog::level::warn;
	case Level::Error:
		return spdlog::level::err;
	}
	std::unreachable();
}

void SetSpdlogLevel(spdlog::logger& logger, const Level level) { logger.set_level(ToSpdlogLevel(level)); }
} // namespace pmon::lin::util::log

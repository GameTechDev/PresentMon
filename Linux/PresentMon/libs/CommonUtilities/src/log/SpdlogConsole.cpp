// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CommonUtilities/log/LogLevel.h"
#include "spdlog/common.h"
#include <CommonUtilities/log/SpdlogConsole.h>

#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogSpdlog.h>

#include <memory>
#include <spdlog/details/log_msg.h>
#include <spdlog/formatter.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>

namespace pmon::lin::util::log {
namespace {
[[nodiscard]] Level LevelFromSpdlog(const spdlog::level::level_enum level)
{
	switch (level) {
	case spdlog::level::trace:
		return Level::Trace;
	case spdlog::level::debug:
		return Level::Debug;
	case spdlog::level::info:
		return Level::Info;
	case spdlog::level::warn:
		return Level::Warn;
	case spdlog::level::err:
	case spdlog::level::critical:
		return Level::Error;
	default:
		return Level::Info;
	}
}

class PmonConsoleFormatter final : public spdlog::formatter
{
public:
	void format(const spdlog::details::log_msg& msg, spdlog::memory_buf_t& dest) override
	{
		const std::string payload(msg.payload.data(), msg.payload.size());
		const bool ansiColors = ShouldUseAnsiColorsForFd(STDERR_FILENO);
		const std::string line = FormatLogLine(kPmonTag, LevelFromSpdlog(msg.level), payload, ansiColors);
		dest.append(line.data(), line.data() + line.size());
	}

	[[nodiscard]] std::unique_ptr<formatter> clone() const override { return std::make_unique<PmonConsoleFormatter>(); }
};
} // namespace

void InitSpdlogConsole()
{
	auto logger = spdlog::stderr_color_mt("presentmon");
	logger->set_formatter(std::make_unique<PmonConsoleFormatter>());
	spdlog::set_default_logger(std::move(logger));
}

void ApplySpdlogLevel(const std::string& token)
{
	if (const auto level = ParseLevel(token)) {
		spdlog::set_level(ToSpdlogLevel(*level));
		return;
	}
	spdlog::warn("unknown log level '{}', using info", token);
	spdlog::set_level(spdlog::level::info);
}
} // namespace pmon::lin::util::log

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CommonUtilities/log/LogLevel.h"
#include "spdlog/common.h"
#include "spdlog/sinks/sink.h"
#include <CommonUtilities/log/IsolatedEnvLogger.h>

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogSpdlog.h>

#include <memory>
#include <mutex>
#include <spdlog/logger.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>
#include <unistd.h>

namespace pmon::lin::util::log {
IsolatedEnvLogger::IsolatedEnvLogger(IsolatedEnvLoggerConfig config)
	: config_(config)
{}

void IsolatedEnvLogger::WriteRaw(const std::string& line)
{
	if (destination_ == LogDestination::Stderr) {
		(void)!::write(STDERR_FILENO, line.data(), line.size());
		return;
	}
	if (destination_ == LogDestination::File && !filePath_.empty()) {
		std::ofstream out(filePath_, std::ios::app);
		if (out) {
			out << line;
		}
	}
}

void IsolatedEnvLogger::EnsureInitialized()
{
	std::lock_guard lock(initMutex_);
	if (initialized_) {
		return;
	}
	initialized_ = true;

	const char* pDestEnv = std::getenv(config_.destEnvVar);
	if (pDestEnv == nullptr || pDestEnv[0] == '\0') {
		return;
	}

	const LogDestination destination = ParseLogDestination(std::string(pDestEnv));
	if (destination == LogDestination::Disabled) {
		return;
	}

	Level minLevel = config_.defaultMinLevel;
	const char* pLevelEnv = std::getenv(config_.levelEnvVar);
	if (pLevelEnv != nullptr && pLevelEnv[0] != '\0') {
		if (const auto parsed = ParseLevel(std::string(pLevelEnv))) {
			minLevel = *parsed;
		}
	}

	loggingEnabled_ = true;
	destination_ = destination;
	minLevel_ = minLevel;
	if (destination_ == LogDestination::File) {
		filePath_ = std::string(pDestEnv);
	}

	if (config_.formatLineTag != nullptr) {
		return;
	}

	auto attachLogger = [&](std::shared_ptr<spdlog::sinks::sink> sink, const char* pattern) {
		logger_ = std::make_shared<spdlog::logger>(config_.registryName, std::move(sink));
		if (pattern != nullptr) {
			logger_->set_pattern(pattern);
		}
		SetSpdlogLevel(*logger_, minLevel);
		spdlog::register_logger(logger_);
	};

	if (destination == LogDestination::Stderr) {
		attachLogger(std::make_shared<spdlog::sinks::stderr_color_sink_mt>(), config_.spdlogPattern);
		return;
	}

	const char* filePattern =
		config_.spdlogPatternPlain != nullptr ? config_.spdlogPatternPlain : config_.spdlogPattern;
	const std::string filePath(pDestEnv);
	try {
		attachLogger(std::make_shared<spdlog::sinks::basic_file_sink_mt>(filePath, false), filePattern);
		// File logs are the only live injected framework diagnostic stream, so make every accepted line immediately observable.
		logger_->flush_on(spdlog::level::trace);
	} catch (const spdlog::spdlog_ex& ex) {
		destination_ = LogDestination::Stderr;
		filePath_.clear();
		attachLogger(std::make_shared<spdlog::sinks::stderr_color_sink_mt>(), config_.spdlogPattern);
		logger_->error("failed to open {} file '{}': {} (falling back to stderr)", config_.destEnvVar, filePath,
					   ex.what());
	}
}

void IsolatedEnvLogger::Write(const Level level, const std::string& message)
{
	EnsureInitialized();
	if (!loggingEnabled_ || LevelRank(level) < LevelRank(minLevel_)) {
		return;
	}
	if (config_.formatLineTag != nullptr) {
		const bool ansiColors = destination_ == LogDestination::Stderr && ShouldUseAnsiColorsForFd(STDERR_FILENO);
		WriteRaw(FormatLogLine(config_.formatLineTag, level, message, ansiColors));
		return;
	}
	if (logger_ == nullptr || !logger_->should_log(ToSpdlogLevel(level))) {
		return;
	}
	logger_->log(ToSpdlogLevel(level), "{}", message);
}

void IsolatedEnvLogger::WritePreformatted(const Level level, const std::string& line)
{
	if (!Enabled(level)) {
		return;
	}
	WriteRaw(line);
}

bool IsolatedEnvLogger::Enabled(const Level level)
{
	EnsureInitialized();
	return loggingEnabled_ && LevelRank(level) >= LevelRank(minLevel_);
}
} // namespace pmon::lin::util::log

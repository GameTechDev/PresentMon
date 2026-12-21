// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogLevel.h>

#include <memory>
#include <mutex>
#include <string>

namespace spdlog {
class logger;
}

namespace pmon::lin::util::log {
/// Names and defaults for an env-driven logger isolated from the process default.
struct IsolatedEnvLoggerConfig
{
	const char* registryName = nullptr;
	const char* destEnvVar = nullptr;
	const char* levelEnvVar = nullptr;
	const char* spdlogPattern = nullptr;
	/// When set, used for file sinks instead of `spdlogPattern` (avoids ANSI in log files).
	const char* spdlogPatternPlain = nullptr;
	/// When set, `Write` emits `FormatLogLine(formatLineTag, …)` instead of spdlog pattern formatting.
	const char* formatLineTag = nullptr;
	Level defaultMinLevel = Level::Info;
};

/// Lazy env-driven spdlog logger; never touches the process default logger.
class IsolatedEnvLogger
{
public:
	/// Captures env var names and defaults; logger is created on first Write.
	explicit IsolatedEnvLogger(IsolatedEnvLoggerConfig config);

	/// Emits one message when destination/level env permits; no-op when disabled.
	void Write(Level level, const std::string& message);
	/// Emits a preformatted line (including trailing newline) without FormatLogLine wrapping.
	void WritePreformatted(Level level, const std::string& line);
	/// True when a line at `level` would be written (initializes from env on first call).
	[[nodiscard]] bool Enabled(Level level);
private:
	/// Creates the spdlog logger once (under initMutex_).
	void EnsureInitialized();

	/// Writes a fully formatted log line to the configured destination.
	void WriteRaw(const std::string& line);

	IsolatedEnvLoggerConfig config_;
	std::mutex initMutex_;
	bool initialized_ = false;
	bool loggingEnabled_ = false;
	LogDestination destination_ = LogDestination::Disabled;
	Level minLevel_ = Level::Info;
	std::string filePath_;
	std::shared_ptr<spdlog::logger> logger_;
};
} // namespace pmon::lin::util::log

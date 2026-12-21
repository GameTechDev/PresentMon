// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/log/SpdlogInit.h>

#include <CommonUtilities/diag/RecorderLogEvent.h>
#include <CommonUtilities/diag/JsonlLogLine.h>
#include <CommonUtilities/diag/LogFormatMode.h>
#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogLevel.h>
#include <CommonUtilities/log/LogSpdlog.h>

#include <spdlog/common.h>
#include <spdlog/details/log_msg.h>
#include <spdlog/formatter.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <memory>
#include <string>
#include <utility>

namespace pmon::lin::util::log {
namespace {
diag::LogFormatMode gRecorderLogFormat_ = diag::LogFormatMode::Text;
std::atomic<LogDestination> gRecorderLogDestination_{LogDestination::Stderr};

/// Set by WriteRecorderLogEvent for the duration of one synchronous spdlog call on this thread.
thread_local const diag::ActiveLogEvent* tActiveEvent_ = nullptr;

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

/// JSONL line of `msg` with the event attached on this thread, tagged with `component`.
[[nodiscard]] std::string FormatRecorderJsonl_(const spdlog::details::log_msg& msg, const std::string& component)
{
	const diag::ActiveLogEvent* event = diag::CurrentRecorderLogEvent();
	return diag::FormatJsonlLogLine({
		.level = LevelFromSpdlog(msg.level),
		.component = component,
		.eventCode = event != nullptr ? event->code : std::string_view{},
		.message = std::string_view(msg.payload.data(), msg.payload.size()),
		.fields = event != nullptr ? event->fields : nullptr,
		.pid = (uint32_t)getpid(),
		.tid = (uint32_t)syscall(SYS_gettid),
	});
}

/// Formats recorder records as tagged text or JSONL, with ANSI enabled only for the stderr destination.
class PmonFormatter final : public spdlog::formatter
{
public:
	/// Creates a formatter that conditionally adds ANSI colors to text output; `tag` names text lines, `component` JSONL records.
	PmonFormatter(const bool ansiColors, std::string tag, std::string component)
		: ansiColors_(ansiColors)
		, tag_(std::move(tag))
		, component_(std::move(component))
	{}

	/// Appends one formatted recorder record to the spdlog destination buffer.
	void format(const spdlog::details::log_msg& msg, spdlog::memory_buf_t& dest) override
	{
		const std::string_view payload(msg.payload.data(), msg.payload.size());
		const Level level = LevelFromSpdlog(msg.level);
		const diag::ActiveLogEvent* event = diag::CurrentRecorderLogEvent();
		const std::string_view code = event != nullptr ? event->code : std::string_view{};
		const diag::LogFields* fields = event != nullptr ? event->fields : nullptr;
		if (gRecorderLogFormat_ == diag::LogFormatMode::Jsonl) {
			const std::string line = FormatRecorderJsonl_(msg, component_);
			dest.append(line.data(), line.data() + line.size());
			return;
		}
		const std::string text = std::string(payload) + diag::FormatTextEventSuffix(code, fields);
		const std::string line = FormatLogLine(tag_, level, text, ansiColors_);
		dest.append(line.data(), line.data() + line.size());
	}

	/// Clones this formatter for spdlog sink configuration.
	[[nodiscard]] std::unique_ptr<formatter> clone() const override
	{
		return std::make_unique<PmonFormatter>(ansiColors_, tag_, component_);
	}
private:
	/// Whether text records include terminal color escapes.
	bool ansiColors_ = false;
	/// Tag written in text lines, such as `PMON` or `PB2`.
	std::string tag_;
	/// Component written in JSONL records, such as `recorder` or `pb2`.
	std::string component_;
};

/// Lowercase copy of `text` for the JSONL component name.
[[nodiscard]] std::string LowercaseAscii_(const std::string& text)
{
	std::string lowered = text;
	for (char& c : lowered) {
		c = (char)std::tolower((unsigned char)c);
	}
	return lowered;
}

/// Resolves an explicit recorder format token, defaulting unknown values to text.
[[nodiscard]] diag::LogFormatMode ResolveRecorderFormat_(const std::string& token)
{
	if (const auto parsed = diag::ParseLogFormatMode(token)) {
		return *parsed;
	}
	return diag::LogFormatMode::Text;
}
} // namespace

void InitSpdlog(const std::string& destination, const std::string& formatToken, const std::string& tag)
{
	gRecorderLogFormat_ = ResolveRecorderFormat_(formatToken);
	const std::string component = tag == kPmonTag ? std::string("recorder") : LowercaseAscii_(tag);

	std::shared_ptr<spdlog::sinks::sink> sink;
	bool ansiColors = false;
	const LogDestination destinationType = ParseLogDestination(destination);
	switch (destinationType) {
	case LogDestination::Disabled:
		sink = std::make_shared<spdlog::sinks::null_sink_mt>();
		break;
	case LogDestination::Stderr:
		sink = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
		ansiColors = ShouldUseAnsiColorsForFd(STDERR_FILENO);
		break;
	case LogDestination::File:
		sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(destination, true);
		break;
	}

	auto logger = std::make_shared<spdlog::logger>("presentmon", std::move(sink));
	logger->set_formatter(std::make_unique<PmonFormatter>(ansiColors, tag, component));
	if (destinationType == LogDestination::Disabled) {
		logger->set_level(spdlog::level::off);
	}
	if (destinationType == LogDestination::File) {
		// Flush every accepted line so tailing tools can observe file logs immediately.
		logger->flush_on(spdlog::level::trace);
	}
	spdlog::set_default_logger(std::move(logger));
	gRecorderLogDestination_.store(destinationType, std::memory_order_release);
}

void ApplySpdlogLevel(const std::string& token)
{
	if (gRecorderLogDestination_.load(std::memory_order_acquire) == LogDestination::Disabled) {
		spdlog::set_level(spdlog::level::off);
		return;
	}
	if (const auto level = ParseLevel(token)) {
		spdlog::set_level(ToSpdlogLevel(*level));
		return;
	}
	spdlog::warn("unknown log level '{}', using info", token);
	spdlog::set_level(spdlog::level::info);
}
} // namespace pmon::lin::util::log

namespace pmon::lin::util::diag {
const ActiveLogEvent* CurrentRecorderLogEvent() { return log::tActiveEvent_; }

bool RecorderLogEnabled(const log::Level level)
{
	// A disabled destination keeps the logger level at off, so the level check covers it.
	return spdlog::should_log(log::ToSpdlogLevel(level));
}

void WriteRecorderLogEvent(const log::Level level, const std::string_view code, const LogFields& fields,
					   const std::string& message)
{
	const ActiveLogEvent event{.code = code, .fields = &fields};
	// The console logger is synchronous, so the formatter runs on this thread inside the call below.
	struct Scope
	{
		explicit Scope(const ActiveLogEvent* e) { log::tActiveEvent_ = e; }
		~Scope() { log::tActiveEvent_ = nullptr; }
	} scope(&event);
	spdlog::log(log::ToSpdlogLevel(level), "{}", message);
}
} // namespace pmon::lin::util::diag

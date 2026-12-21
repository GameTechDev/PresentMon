// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <InjectedFramework/Log.h>

#include <InjectedFramework/FrameworkEnvironment.h>

#include <CommonUtilities/diag/JsonlLogLine.h>
#include <CommonUtilities/diag/LogFormatMode.h>
#include <CommonUtilities/log/IsolatedEnvLogger.h>
#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogLevel.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>

namespace pmon::lin::ifr {
using namespace util;

namespace {
/// Process-wide injected framework logger writing to the env-specified isolated log destination.
log::IsolatedEnvLogger gFrameworkLogger_({
	.registryName = "VLAY",
	.destEnvVar = kPmonFrameworkLogEnv,
	.levelEnvVar = kPmonFrameworkLogLevelEnv,
	.spdlogPattern = log::kSpdlogVlayPatternPmvl,
	.spdlogPatternPlain = log::kSpdlogVlayPatternPmvlPlain,
	.formatLineTag = log::kPmvlTag,
});

[[nodiscard]] diag::LogFormatMode FormatMode_()
{
	static const diag::LogFormatMode mode = [] {
		if (const char* raw = std::getenv(kPmonFrameworkLogFormatEnv); raw != nullptr) {
			if (const auto parsed = diag::ParseLogFormatMode(raw)) {
				return *parsed;
			}
		}
		return diag::LogFormatMode::Text;
	}();
	return mode;
}

void Emit_(const log::Level level, const std::string_view code, const diag::LogFields* fields,
		   const std::string& message)
{
	const bool local = gFrameworkLogger_.Enabled(level);
	if (local && FormatMode_() == diag::LogFormatMode::Jsonl) {
		const std::string line = diag::FormatJsonlLogLine({
			.level = level,
			.component = kLogComponent,
			.eventCode = code,
			.message = message,
			.fields = fields,
			.pid = (uint32_t)getpid(),
			.tid = (uint32_t)syscall(SYS_gettid),
		});
		gFrameworkLogger_.WritePreformatted(level, line);
		return;
	}
	if (!local) {
		return;
	}
	if (code.empty() && fields == nullptr) {
		gFrameworkLogger_.Write(level, message);
		return;
	}
	gFrameworkLogger_.Write(level, message + diag::FormatTextEventSuffix(code, fields));
}
} // namespace

bool LogEnabled(const log::Level level) { return gFrameworkLogger_.Enabled(level); }

void WriteFormattedLine(const log::Level level, const std::string& message) { Emit_(level, {}, nullptr, message); }

void WriteFormattedEvent(const log::Level level, const std::string_view code, const diag::LogFields& fields,
						 const std::string& message)
{
	Emit_(level, code, &fields, message);
}
} // namespace pmon::lin::ifr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "InjectionEnvironment.h"

#include <InjectedFramework/FrameworkEnvironment.h>

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogLevel.h>

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <ranges>
#include <string>

namespace pmon::lin::ses::inj {
using namespace util;
namespace vi = std::views;
using Mode = ifr::EnvironmentEdit::Mode;

void EnvironmentBuilder::Apply(const std::vector<ifr::EnvironmentEdit>& edits)
{
	for (const ifr::EnvironmentEdit& edit : edits) {
		// Find the variable this edit touches, or start it. A list edit on a fresh variable starts from the inherited
		// value, which is read here exactly once per variable.
		auto found = std::ranges::find(variables_, edit.name, &Variable_::name);
		if (found == variables_.end()) {
			std::string inherited;
			if (edit.mode == Mode::PrependPath) {
				if (const char* current = std::getenv(edit.name.c_str()); current != nullptr) {
					inherited = current;
				}
			}
			variables_.push_back(Variable_{.name = edit.name, .value = inherited});
			found = std::prev(variables_.end());
		}
		Variable_& variable = *found;

		if (edit.mode == Mode::Set) {
			variable.value = edit.value;
			continue;
		}

		// Prepend: the edit's entry comes first, followed by the entries already composed, with any copy of the
		// entry removed. Empty entries are kept, matching the historical environment composition.
		std::string composed = edit.value;
		if (!variable.value.empty()) {
			for (const auto entry : variable.value | vi::split(':')) {
				const std::string text(entry.begin(), entry.end());
				if (text != edit.value) {
					composed += ':';
					composed += text;
				}
			}
		}
		variable.value = composed;
	}
}

std::vector<std::string> EnvironmentBuilder::Entries() const
{
	std::vector<std::string> entries;
	entries.reserve(variables_.size());
	for (const Variable_& variable : variables_) {
		entries.push_back(variable.name + "=" + variable.value);
	}
	return entries;
}

std::vector<ifr::EnvironmentEdit> FrameworkLogEdits(const std::optional<ChildFrameworkLogOptions>& frameworkLog)
{
	if (!frameworkLog || log::LogDestinationDisabled(frameworkLog->destination)) {
		return {};
	}
	std::vector<ifr::EnvironmentEdit> edits{
		ifr::EnvironmentEdit{.name = ifr::kPmonFrameworkLogEnv, .value = frameworkLog->destination, .mode = Mode::Set},
		ifr::EnvironmentEdit{.name = ifr::kPmonFrameworkLogLevelEnv, .value = frameworkLog->level, .mode = Mode::Set},
	};
	if (!frameworkLog->format.empty()) {
		edits.push_back(ifr::EnvironmentEdit{
			.name = ifr::kPmonFrameworkLogFormatEnv, .value = frameworkLog->format, .mode = Mode::Set});
	}
	// Color codes only make sense on an interactive stderr in text mode; JSONL consumers must not see escapes.
	if (log::ParseLogDestination(frameworkLog->destination) == log::LogDestination::Stderr &&
		log::ShouldUseAnsiColorsForFd(STDERR_FILENO) && frameworkLog->format != "jsonl") {
		edits.push_back(ifr::EnvironmentEdit{.name = "FORCE_COLOR", .value = "1", .mode = Mode::Set});
	}
	return edits;
}
} // namespace pmon::lin::ses::inj

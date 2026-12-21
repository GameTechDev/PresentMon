// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/EnvironmentEdit.h>

#include <Session/SessionRun.h>

#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::ses::inj {
/// Composes the child's environment from injection-method edits and session edits. Each variable is held once and
/// keeps first-touch order, so `Entries()` is stable for logs and tests.
class EnvironmentBuilder
{
public:
	/// Applies `edits` in order. A PrependPath edit on a variable not yet touched starts from the inherited value.
	void Apply(const std::vector<ifr::EnvironmentEdit>& edits);
	/// `NAME=value` entries for every touched variable, in first-touch order, for the supervisor spawn.
	[[nodiscard]] std::vector<std::string> Entries() const;
private:
	/// One touched variable and its composed value so far.
	struct Variable_
	{
		/// Variable name; unique within `variables_`.
		std::string name;
		/// Composed value: for list variables, the entries in their final order.
		std::string value;
	};
	/// Touched variables in first-touch order; each name appears at most once.
	std::vector<Variable_> variables_;
};

/// Edits that point the child's framework logger at the requested destination, level and format. Empty when logging is
/// disabled, so children keep the runtime defaults; `FORCE_COLOR` is added only for an ANSI-capable stderr text sink.
[[nodiscard]] std::vector<ifr::EnvironmentEdit> FrameworkLogEdits(
	const std::optional<ChildFrameworkLogOptions>& frameworkLog);
} // namespace pmon::lin::ses::inj

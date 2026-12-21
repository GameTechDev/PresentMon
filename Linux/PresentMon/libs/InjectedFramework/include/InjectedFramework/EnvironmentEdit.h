// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::ifr {
/// One environment variable change a recorder-side injection method asks for. Edits are plain data so that an
/// API's loader knowledge can be built without linking Session; Session applies them in order to one builder.
struct EnvironmentEdit
{
	/// How `value` combines with the variable's current value.
	enum class Mode
	{
		/// Replace the variable with `value`.
		Set,
		/// Put `value` first in a colon-separated list and remove other occurrences of it.
		PrependPath,
	};

	/// Environment variable name.
	std::string name;
	/// New value for Set, or the single list entry for PrependPath.
	std::string value;
	/// Combination rule applied against the variable's current value.
	Mode mode = Mode::Set;
};
} // namespace pmon::lin::ifr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamEvent.h>

#include <cstddef>

namespace pmon::lin::msr {
namespace {
/// Index of the first `StreamPayload` alternative that is not converted by `StreamPayloadAsDouble`.
/// Must match the variant order in `StreamEvent.h` (numeric prefix, then string).
constexpr std::size_t kStringAlternativeIndex = 4;
} // namespace

std::optional<double> StreamPayloadAsDouble(const StreamPayload& value)
{
	const std::size_t index = value.index();
	if (index >= kStringAlternativeIndex) {
		return std::nullopt;
	}
	// `index` selects among the contiguous numeric alternatives only (see header).
	switch (index) {
	case 0:
		return std::get<0>(value);
	case 1:
		return static_cast<double>(std::get<1>(value));
	case 2:
		return static_cast<double>(std::get<2>(value));
	case 3:
		return static_cast<double>(std::get<3>(value));
	default:
		return std::nullopt;
	}
}
} // namespace pmon::lin::msr

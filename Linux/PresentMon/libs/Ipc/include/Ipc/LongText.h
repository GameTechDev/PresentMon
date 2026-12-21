// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cereal/cereal.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace pmon::lin::ipc {
/// Largest LongText one record carries (keeps every record under MaxDatagramBytes of its channel).
inline constexpr std::size_t kLongTextMaxBytes = 60000;

/// Text field of up to kLongTextMaxBytes (uint16 length on the wire, rejected when longer).
struct LongText
{
	std::string value{};

	template <class Archive>
	void save(Archive& archive) const
	{
		if (value.size() > kLongTextMaxBytes) {
			// Reject rather than clamp: a clamped packet would decode as a shorter string with no sign of data loss.
			throw cereal::Exception("text longer than its capacity");
		}
		const auto length = (uint16_t)value.size();
		archive(length);
		archive(cereal::binary_data(value.data(), length));
	}
	template <class Archive>
	void load(Archive& archive)
	{
		uint16_t length = 0;
		archive(length);
		if (length > kLongTextMaxBytes) {
			throw cereal::Exception("text longer than its capacity");
		}
		value.resize(length);
		archive(cereal::binary_data(value.data(), length));
	}
};
} // namespace pmon::lin::ipc

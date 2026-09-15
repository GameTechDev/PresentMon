// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::util {
/// Returns true when both strings have the same length and ASCII case-insensitive content.
[[nodiscard]] bool EqualsIgnoreCase(const std::string& a, const std::string& b);

/// Trims leading and trailing ASCII whitespace; returns a new string.
[[nodiscard]] std::string Trim(const std::string& value);
} // namespace pmon::lin::util

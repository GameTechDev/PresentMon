// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::util {
/// Reads an entire file into a string; returns empty on open/read failure.
[[nodiscard]] std::string ReadFileToString(const std::string& path);
} // namespace pmon::lin::util

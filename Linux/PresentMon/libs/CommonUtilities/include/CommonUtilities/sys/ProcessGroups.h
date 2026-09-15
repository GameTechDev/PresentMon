// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::util {
/// True when the process has primary or supplementary membership in groupName.
[[nodiscard]] bool ProcessHasUnixGroup(const std::string& groupName);
} // namespace pmon::lin::util

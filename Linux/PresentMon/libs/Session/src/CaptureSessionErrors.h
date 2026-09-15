// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::ses {
[[noreturn]] void ThrowCaptureSessionError(std::string message, int exitCode = 1);
} // namespace pmon::lin::ses

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionErrors.h"

#include <Session/SessionCaptureOutputs.h>

#include <utility>

namespace pmon::lin::ses {
void ThrowCaptureSessionError(std::string message, const int exitCode)
{
	throw SessionError(std::move(message), exitCode);
}
} // namespace pmon::lin::ses

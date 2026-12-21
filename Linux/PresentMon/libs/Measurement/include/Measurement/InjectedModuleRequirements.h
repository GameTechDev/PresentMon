// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>
#include <vector>

namespace pmon::lin::msr {
/** Injected framework modules (PMON_MODULES tokens) that the registered providers need in the child: the union of
 * every provider's registered injectedModules, in provider priority order, without duplicates. The session starts its
 * module request from this list and adds the capture's own modules (overlay, inspection). */
[[nodiscard]] std::vector<std::string> RequiredInjectedModules();
} // namespace pmon::lin::msr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::ses {
/// Sends SIGTERM to the presenting process when `workloadPid` is alive (framework-reported presenter).
void AutokillPresentWorkload(int workloadPid, int directChildPid);
} // namespace pmon::lin::ses

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "CaptureSessionSegment.h"
#include "CaptureSessionWorkload.h"

namespace pmon::lin::ses {
/// Seeds static frame-export columns into the segment collector hold-last map.
void RefreshStaticExportSeeds(CaptureSessionWorkload& workload, CaptureSessionSegment& segment,
							  bool workloadBoundOnly = false);
} // namespace pmon::lin::ses

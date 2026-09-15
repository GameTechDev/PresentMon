// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Reporting/CaptureSegmentPackages.h>

#include <filesystem>
#include <optional>

namespace pmon::lin::rpt {
struct CaptureSegmentFrameOutputOptions
{
	std::filesystem::path outNameBase;
	std::optional<unsigned> segmentIndex;
};

void WriteCaptureSegmentFrameCsv(const CaptureSegmentFramePackage& framePackage,
								 const CaptureSegmentFrameOutputOptions& options);
} // namespace pmon::lin::rpt

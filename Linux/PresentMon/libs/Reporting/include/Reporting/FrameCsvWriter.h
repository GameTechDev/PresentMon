// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Reporting/CaptureSegmentPackages.h>

#include <cstddef>
#include <optional>
#include <ostream>
#include <string>

namespace pmon::lin::rpt {
struct FrameCsvOptions
{
	std::optional<std::string> outputPath;
};

[[nodiscard]] std::string FormatFrameCsv(const CaptureSegmentFramePackage& framePackage);

/// Number of data rows FormatFrameCsv writes for this package (0 when no CSV is written).
[[nodiscard]] std::size_t CountFrameCsvRows(const CaptureSegmentFramePackage& framePackage);

void WriteFrameCsv(const CaptureSegmentFramePackage& framePackage, const FrameCsvOptions& options,
				   std::ostream* out = nullptr);
} // namespace pmon::lin::rpt

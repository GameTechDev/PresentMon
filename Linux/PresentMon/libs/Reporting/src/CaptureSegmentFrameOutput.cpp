// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/CaptureSegmentFrameOutput.h>

#include <Reporting/FrameCsvWriter.h>

#include <format>
#include <filesystem>

namespace fs = std::filesystem;
namespace pmon::lin::rpt {
namespace {
[[nodiscard]] fs::path FramesCsvPath_(const fs::path& outNameBase, const std::optional<unsigned> segmentIndex)
{
	const fs::path dir = outNameBase.parent_path();
	std::string name = outNameBase.stem().string();
	if (segmentIndex) {
		name += std::format("_{:03d}", *segmentIndex);
	}
	return fs::path(dir / name).string() + "_frames.csv";
}
} // namespace

void WriteCaptureSegmentFrameCsv(const CaptureSegmentFramePackage& framePackage,
								 const CaptureSegmentFrameOutputOptions& options)
{
	FrameCsvOptions csvOpts{};
	csvOpts.outputPath = FramesCsvPath_(options.outNameBase, options.segmentIndex).string();
	WriteFrameCsv(framePackage, csvOpts, nullptr);
}
} // namespace pmon::lin::rpt

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamPollSchedule.h>
#include <Measurement/StreamValueFormat.h>

#include <iosfwd>
#include <string_view>

namespace pmon::lin::msr {
[[nodiscard]] std::string_view DescribeValueKind(ValueKind kind);
[[nodiscard]] std::string_view DescribePhysicalUnit(PhysicalUnit unit);
[[nodiscard]] std::string_view DescribeScalePrefix(ScalePrefix prefix);
[[nodiscard]] std::string_view DescribeStreamPollMode(StreamPollMode mode);
[[nodiscard]] std::string_view DescribeStreamResolutionScope(StreamResolutionScope scope);
[[nodiscard]] std::string_view DescribeStreamCatalogAvailability(StreamCatalogAvailability availability);

struct StreamCatalogListOptions
{
	/// When false, only \c StreamVisibility::Public rows are listed and the visibility column is omitted.
	bool showPrivate = false;
};

/// Human-readable aligned table for \c presentmon list-streams.
void PrintStreamCatalog(std::ostream& out, const StreamCatalog& catalog, const StreamCatalogListOptions& options = {});

/// RFC-style CSV (header row plus catalog rows); same columns as \c PrintStreamCatalog.
void PrintStreamCatalogCsv(std::ostream& out, const StreamCatalog& catalog,
						   const StreamCatalogListOptions& options = {});

/// Tab-separated value/poll columns (tests and machine parsing).
void AppendStreamCatalogFormatColumns(std::ostream& out, const StreamValueFormat& valueFormat,
									  const StreamPollSchedule& pollSchedule);
} // namespace pmon::lin::msr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayProto.h>

#include <cstdint>
#include <vector>

namespace pmon::lin::ovl {
/// Newest point published for one series.
struct SeriesNewest
{
	/// Series the point belongs to.
	uint16_t seriesId = 0;
	/// Point time (recorder monotonic nanoseconds).
	int64_t timestampNs = 0;
	/// SeriesTag of `payload`.
	uint8_t tag = (uint8_t)SeriesTag::Missing;
	/// Value bits.
	uint64_t payload = 0;
};

/// Overlay channel counters (recorder lifetime).
struct OverlayChannelStats
{
	/// Overlay connections accepted, and the ones open now.
	uint64_t connections = 0;
	uint64_t openConnections = 0;
	/// Control records posted to connections.
	uint64_t controlPosted = 0;
	/// Series points posted to connections (counted per receiving connection).
	uint64_t pointsPosted = 0;
	/// Series posts the reactor refused (each one forces a resync).
	uint64_t postFailures = 0;
	/// Full-state resyncs completed after a failure.
	uint64_t resyncs = 0;
	/// Current locked presenter pid (0 = none) and panel visibility.
	uint32_t presenterPid = 0;
	bool visible = true;
	/// Newest point posted per series, in series id order.
	std::vector<SeriesNewest> newest{};
};
} // namespace pmon::lin::ovl

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecord.h>

namespace pmon::lin::agg {
namespace msr = pmon::lin::msr;

std::optional<double> FrameFieldScalar(const FrameRecord& record, const msr::StreamId streamId)
{
	const auto it = record.frameFields.find(streamId);
	if (it == record.frameFields.end()) {
		return std::nullopt;
	}
	return msr::StreamPayloadAsDouble(it->second);
}

std::optional<std::uint64_t> FrameFieldU64(const FrameRecord& record, const msr::StreamId streamId)
{
	const auto it = record.frameFields.find(streamId);
	if (it == record.frameFields.end()) {
		return std::nullopt;
	}
	if (const auto* asU64 = std::get_if<std::uint64_t>(&it->second)) {
		return *asU64;
	}
	if (const auto* asU32 = std::get_if<std::uint32_t>(&it->second)) {
		return *asU32;
	}
	if (const auto magnitude = msr::StreamPayloadAsDouble(it->second)) {
		return static_cast<std::uint64_t>(*magnitude);
	}
	return std::nullopt;
}

std::optional<double> PresentStartMsForStream(const FrameRecord& record, const msr::StreamId streamId)
{
	return FrameFieldScalar(record, streamId);
}

std::optional<double> PresentEndMsForStreams(const FrameRecord& record, const msr::StreamId endStreamId,
											 const msr::StreamId startStreamId,
											 const msr::StreamId timeInPresentStreamId)
{
	if (const std::optional<double> end = FrameFieldScalar(record, endStreamId)) {
		return end;
	}
	const std::optional<double> start = FrameFieldScalar(record, startStreamId);
	const std::optional<double> duration = FrameFieldScalar(record, timeInPresentStreamId);
	if (start && duration) {
		return *start + *duration;
	}
	return std::nullopt;
}
} // namespace pmon::lin::agg

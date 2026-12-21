// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ui/SeriesBuffer.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace pmon::lin::ui {
double SeriesPointAsDouble(const SeriesPointValue& point)
{
	if (point.missing) {
		return 0.0;
	}
	switch (point.kind) {
	case SeriesKind::Double:
		return std::bit_cast<double>(point.bits);
	case SeriesKind::Int64:
	case SeriesKind::Enum:
		return (double)(int64_t)point.bits;
	case SeriesKind::UInt64:
		return (double)point.bits;
	case SeriesKind::Bool:
		return point.bits != 0 ? 1.0 : 0.0;
	}
	return 0.0;
}

void SeriesFrame::Add(SeriesSnapshot snapshot)
{
	const auto found = index_.find(snapshot.spec.token);
	if (found != index_.end()) {
		series_[found->second] = std::move(snapshot);
		return;
	}
	index_.emplace(snapshot.spec.token, series_.size());
	series_.push_back(std::move(snapshot));
}

const SeriesSnapshot* SeriesFrame::Find(const std::string& token) const
{
	const auto found = index_.find(token);
	return found == index_.end() ? nullptr : &series_[found->second];
}

SeriesBuffer::SeriesBuffer(SeriesSpec spec, const uint32_t windowMs)
	: spec_(std::move(spec))
	, windowMs_(windowMs)
	, capacity_(CapacityFor(spec_, windowMs))
{}

uint32_t SeriesBuffer::CapacityFor(const SeriesSpec& spec, const uint32_t windowMs)
{
	if (spec.use == SeriesUse::Readout) {
		return 1;
	}
	double points = 0.0;
	if (spec.periodNs > 0) {
		// A sub-millisecond period would size the buffer for a rate no producer polls at; clamp to a 1 ms floor.
		const double periodNs = (double)std::max<uint64_t>(spec.periodNs, 1'000'000);
		points = std::ceil((double)windowMs * 1.0e6 / periodNs) + 1.0;
	} else {
		points = std::ceil((double)windowMs / 1000.0 * (double)std::max<uint32_t>(spec.eventRateHz, 1));
	}
	return (uint32_t)std::clamp(points, 1.0, (double)(1u << 20));
}

void SeriesBuffer::Append_(const SeriesPointValue& point)
{
	++generation_;
	if (point.missing) {
		++missing_;
	}
	points_.push_back(point);
	Prune_();
}

void SeriesBuffer::Prune_()
{
	std::size_t drop = 0;
	if (points_.size() > capacity_) {
		drop = points_.size() - capacity_;
	}
	if (spec_.use == SeriesUse::Graph && !points_.empty()) {
		const int64_t oldestAllowed = points_.back().timestampNs - (int64_t)windowMs_ * 1'000'000;
		while (drop < points_.size() && points_[drop].timestampNs < oldestAllowed) {
			++drop;
		}
	}
	if (drop > 0) {
		points_.erase(points_.begin(), points_.begin() + (std::ptrdiff_t)drop);
		dropped_ += drop;
	}
}

void SeriesBuffer::Push(const int64_t timestampNs, const SeriesKind kind, const uint64_t bits)
{
	const std::lock_guard lock(mutex_);
	Append_(SeriesPointValue{.timestampNs = timestampNs, .bits = bits, .kind = kind, .missing = false});
}

void SeriesBuffer::PushMissing(const int64_t timestampNs)
{
	const std::lock_guard lock(mutex_);
	Append_(SeriesPointValue{.timestampNs = timestampNs, .bits = 0, .kind = spec_.kind, .missing = true});
}

void SeriesBuffer::Clear()
{
	const std::lock_guard lock(mutex_);
	++generation_;
	points_.clear();
}

void SeriesBuffer::SetWindowMs(const uint32_t windowMs)
{
	const std::lock_guard lock(mutex_);
	if (windowMs == windowMs_) {
		return;
	}
	windowMs_ = windowMs;
	capacity_ = CapacityFor(spec_, windowMs);
	++generation_;
	Prune_();
}

SeriesBufferStats SeriesBuffer::StatsLocked_() const
{
	SeriesBufferStats stats{
		.capacity = capacity_,
		.size = (uint32_t)points_.size(),
		.generation = generation_,
		.dropped = dropped_,
		.missing = missing_,
	};
	if (points_.empty()) {
		return stats;
	}
	stats.firstNs = points_.front().timestampNs;
	stats.lastNs = points_.back().timestampNs;
	if (!points_.back().missing) {
		stats.newest = SeriesPointAsDouble(points_.back());
	}
	for (const SeriesPointValue& point : points_) {
		if (point.missing) {
			continue;
		}
		const double value = SeriesPointAsDouble(point);
		stats.min = stats.min ? std::min(*stats.min, value) : value;
		stats.max = stats.max ? std::max(*stats.max, value) : value;
	}
	return stats;
}

SeriesBufferStats SeriesBuffer::Stats() const
{
	const std::lock_guard lock(mutex_);
	return StatsLocked_();
}

SeriesSnapshot SeriesBuffer::Snapshot() const
{
	const std::lock_guard lock(mutex_);
	return SeriesSnapshot{.spec = spec_, .points = points_, .windowMs = windowMs_, .stats = StatsLocked_()};
}
} // namespace pmon::lin::ui

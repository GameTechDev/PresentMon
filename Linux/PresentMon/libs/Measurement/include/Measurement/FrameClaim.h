// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <mutex>
#include <vector>

namespace pmon::lin::msr {
/// Identity of one accepted present: producing process, surface, and the surface's 1-based present serial.
struct FrameKey
{
	/// Producing process.
	uint32_t pid = 0;
	/// Producer-assigned surface id.
	uint64_t surfaceId = 0;
	/// 1-based present serial of the surface (counts failed presents too).
	uint64_t serial = 0;

	auto operator<=>(const FrameKey&) const = default;
};

/// An accepted present as the present provider ingested it: its identity, the measurement group its fields are
/// emitted on, and the timestamp those fields carry.
struct FrameClaim
{
	/// Identity of the present.
	FrameKey key{};
	/// Measurement group of the present; correlated providers emit their optional fields into this group.
	GroupId groupId{};
	/// Timestamp of the present's frame events.
	TimestampNs timestampNs{};
};

/** Receives every ingested present. Called on the ingest thread after the group is allocated and before the
 * present's own fields are emitted, so optional fields emitted here join the group before the essential fields can
 * complete it. Must not block and must not add or remove listeners. */
class IFrameClaimListener
{
public:
	virtual ~IFrameClaimListener() = default;
	/// Called once per ingested present.
	virtual void OnFrameClaimed(const FrameClaim& claim) = 0;
};

/** Fan-out of frame claims to the providers that correlate their measurements with presents by group. Publish holds
 * the bus lock while listeners run, so RemoveListener returns only after any in-flight callback on that listener has
 * finished. A listener must therefore not call AddListener or RemoveListener from its callback. */
class FrameClaimBus
{
public:
	/// Adds `listener` (a listener already present is not added twice).
	void AddListener(IFrameClaimListener& listener);
	/// Removes `listener`; returns after any in-flight OnFrameClaimed call on it (unknown listeners are ignored).
	void RemoveListener(IFrameClaimListener& listener);
	/// Delivers `claim` to every listener in registration order.
	void Publish(const FrameClaim& claim);
private:
	/// Guards `listeners_`; held across Publish so removal waits for in-flight callbacks.
	std::mutex mutex_;
	/// Listeners in registration order (not owned).
	std::vector<IFrameClaimListener*> listeners_;
};
} // namespace pmon::lin::msr

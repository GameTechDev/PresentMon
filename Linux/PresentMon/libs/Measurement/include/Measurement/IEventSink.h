// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "StreamEvent.h"

namespace pmon::lin::msr {
/// Consumer callback interface for coordinator-routed `StreamEvent` delivery.
class IEventSink
{
public:
	virtual ~IEventSink() = default;
	/// Handles one emitted measurement or activity event; must not throw through provider hot paths.
	/// Implementations may receive concurrent `OnEvent` calls from different stream ids; each stream id
	/// is delivered serially. Aggregation sinks synchronize internally.
	virtual void OnEvent(const StreamEvent& event) = 0;
};
} // namespace pmon::lin::msr

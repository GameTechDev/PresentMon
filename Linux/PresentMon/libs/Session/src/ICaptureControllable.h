// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::ses {
/// External control surface for a live capture session (signals, hotkeys). Enqueues control; main thread handles it.
class ICaptureControllable
{
public:
	virtual ~ICaptureControllable() = default;

	virtual void SegmentBoundary() = 0;
	virtual void TerminateWorkload() = 0;
	virtual void TerminateSession() = 0;
};
} // namespace pmon::lin::ses

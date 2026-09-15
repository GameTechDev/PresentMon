// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::ses {
class ICaptureControllable;

/// Thread-backed driver that forwards capture control actions to a session target.
class ICaptureController
{
public:
	virtual ~ICaptureController() = default;

	virtual void Bind(ICaptureControllable& target) = 0;
	virtual void Start() = 0;
	virtual void RequestStop() = 0;
	virtual void Join() = 0;

	virtual void OnPresenterLocked(int64_t lockOnMonotonicNs) { (void)lockOnMonotonicNs; }
	virtual void OnRecordingStarted(int64_t recordingStartMonotonicNs) { (void)recordingStartMonotonicNs; }
};
} // namespace pmon::lin::ses

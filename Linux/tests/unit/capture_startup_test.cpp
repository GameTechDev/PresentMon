// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "ICaptureController.h"
#include "SessionCaptureInternal.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <span>

namespace cap = pmon::lin::ses::cap;
namespace ses = pmon::lin::ses;

namespace {
/// Records whether the capture episode was active when presenter-lock notification arrived.
class ImmediateBoundaryController final : public ses::ICaptureController
{
public:
	explicit ImmediateBoundaryController(const bool& workloadCaptureActive)
		: workloadCaptureActive_(workloadCaptureActive)
	{}

	void Bind(ses::ICaptureControllable&) override {}
	void Start() override {}
	void RequestStop() override {}
	void Join() override {}

	void OnPresenterLocked(const int64_t lockOnMonotonicNs) override
	{
		observedActive_ = workloadCaptureActive_;
		observedLockOnNs_ = lockOnMonotonicNs;
	}

	[[nodiscard]] bool ObservedActive() const { return observedActive_; }
	[[nodiscard]] int64_t ObservedLockOnNs() const { return observedLockOnNs_; }
private:
	const bool& workloadCaptureActive_;
	bool observedActive_ = false;
	int64_t observedLockOnNs_ = -1;
};
} // namespace

TEST_CASE("capture episode is active before immediate timed startup notification", "[unit][ci][capture]")
{
	bool workloadCaptureActive = false;
	ImmediateBoundaryController controller{workloadCaptureActive};
	ses::ICaptureController* controllerPtr = &controller;
	constexpr int64_t lockOnNs = 42;

	cap::ArmCaptureEpisode(workloadCaptureActive, std::span{&controllerPtr, 1}, lockOnNs);

	REQUIRE(workloadCaptureActive);
	REQUIRE(controller.ObservedActive());
	REQUIRE(controller.ObservedLockOnNs() == lockOnNs);
}

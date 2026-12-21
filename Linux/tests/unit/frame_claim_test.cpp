// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/FrameClaim.h>
#include <Measurement/StreamAggregationBinding.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
/// Appends its tag to a shared log on every claim, so delivery order across listeners is observable.
class TaggingListener final : public msr::IFrameClaimListener
{
public:
	TaggingListener(const char tag, std::vector<char>& log)
		: tag_(tag)
		, log_(log)
	{}

	void OnFrameClaimed(const msr::FrameClaim&) override { log_.push_back(tag_); }
private:
	/// Tag appended on each claim.
	char tag_;
	/// Shared delivery log (owned by the test).
	std::vector<char>& log_;
};

/// Counts the claims it receives; safe to read from another thread.
class CountingListener final : public msr::IFrameClaimListener
{
public:
	void OnFrameClaimed(const msr::FrameClaim&) override { calls.fetch_add(1); }

	/// Claims received so far.
	std::atomic<uint64_t> calls{0};
};
} // namespace

TEST_CASE("Frame claim bus delivers in registration order and ignores duplicate listeners", "[unit][ci][frame_claim]")
{
	msr::FrameClaimBus bus;
	std::vector<char> log;
	TaggingListener first('a', log);
	TaggingListener second('b', log);
	bus.AddListener(first);
	bus.AddListener(second);
	bus.AddListener(first);

	bus.Publish(msr::FrameClaim{});
	CHECK(log == std::vector<char>{'a', 'b'});
}

TEST_CASE("Frame claim bus stops delivery to removed listeners only", "[unit][ci][frame_claim]")
{
	msr::FrameClaimBus bus;
	std::vector<char> log;
	TaggingListener first('a', log);
	TaggingListener second('b', log);
	bus.AddListener(first);
	bus.AddListener(second);

	bus.RemoveListener(first);
	bus.RemoveListener(first);
	bus.Publish(msr::FrameClaim{});
	CHECK(log == std::vector<char>{'b'});
}

TEST_CASE("Frame claim bus removal returns only after in-flight claims finish", "[unit][ci][frame_claim]")
{
	msr::FrameClaimBus bus;
	CountingListener listener;
	bus.AddListener(listener);

	std::atomic<bool> stop{false};
	std::thread publisher([&] {
		while (!stop.load()) {
			bus.Publish(msr::FrameClaim{});
		}
	});
	while (listener.calls.load() < 1000) {
		std::this_thread::yield();
	}
	bus.RemoveListener(listener);
	const uint64_t atRemoval = listener.calls.load();
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	stop.store(true);
	publisher.join();
	CHECK(listener.calls.load() == atRemoval);
}

TEST_CASE("Frame keys order by pid, then surface, then serial", "[unit][ci][frame_claim]")
{
	CHECK(msr::FrameKey{.pid = 1, .surfaceId = 2, .serial = 3} < msr::FrameKey{.pid = 1, .surfaceId = 2, .serial = 4});
	CHECK(msr::FrameKey{.pid = 1, .surfaceId = 9, .serial = 0} < msr::FrameKey{.pid = 2, .surfaceId = 0, .serial = 0});
	CHECK(msr::FrameKey{.pid = 3, .surfaceId = 4, .serial = 5} == msr::FrameKey{.pid = 3, .surfaceId = 4, .serial = 5});
}

TEST_CASE("Frame field binding is a frame-grouped scalar with no anchor or segment sampling", "[unit][ci][frame_claim]")
{
	const msr::StreamAggregationBinding optional = msr::aggb::FrameField(msr::ScalarKind::UInt64);
	CHECK(optional.participation == msr::StreamAggregationParticipation::Frame);
	CHECK(optional.frameEssentiality == msr::FrameStreamEssentiality::Optional);
	CHECK(optional.valueKind == msr::ScalarKind::UInt64);
	CHECK_FALSE(optional.frameTimeAnchor);
	CHECK_FALSE(optional.segmentSampleEachEvent);
	CHECK_FALSE(optional.holdSemantics);

	const msr::StreamAggregationBinding essential =
		msr::aggb::FrameField(msr::ScalarKind::Double, msr::FrameStreamEssentiality::Essential);
	CHECK(essential.frameEssentiality == msr::FrameStreamEssentiality::Essential);
	CHECK(essential.valueKind == msr::ScalarKind::Double);
}

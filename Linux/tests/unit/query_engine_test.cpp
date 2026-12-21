// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/QueryEngine.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;

namespace {
/// Closed-form EMA over (timestamp, value) pairs sorted by time; same recurrence as the engine.
double EmaOver_(const std::vector<std::pair<std::uint64_t, double>>& samples, const double tau)
{
	double ema = samples.front().second;
	for (std::size_t i = 1; i < samples.size(); ++i) {
		const double decay = std::exp(-(double)(samples[i].first - samples[i - 1].first) / tau);
		ema = decay * ema + (1.0 - decay) * samples[i].second;
	}
	return ema;
}

msr::StreamAggregationBinding DoubleSegment_() { return msr::aggb::kSegmentDefault; }
msr::StreamAggregationBinding DoubleHold_() { return msr::aggb::kSegmentHold; }
msr::StreamAggregationBinding DoubleFrame_() { return msr::aggb::kFrameOptionalSegmentSample; }
msr::StreamAggregationBinding UInt64Frame_() { return msr::aggb::kFrameEssentialUInt64; }
msr::StreamAggregationBinding EnumSegment_()
{
	msr::StreamAggregationBinding binding = msr::aggb::kSegmentDefault;
	binding.valueKind = msr::ScalarKind::Enum;
	binding.enumId = 1;
	return binding;
}

[[nodiscard]] agg::QueryHandle RegisterElements_(agg::QueryEngine& engine,
												 std::initializer_list<agg::QueryElement> elements,
												 agg::WindowSpec window)
{
	const std::vector<agg::QueryElement> list(elements);
	return engine.Register(list, window);
}
} // namespace

TEST_CASE("QueryEngine window edges Partial and NoData", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 100};
	const agg::QueryHandle handle = RegisterElements_(engine, {{.streamId = stream, .stat = agg::MeanStat{}}}, window);

	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{50}, .value = 10.0});
	const agg::QueryResult partial = engine.Poll(handle, msr::TimestampNs{100});
	REQUIRE(partial.items.size() == 1);
	CHECK(partial.items[0].status == agg::ItemStatus::Partial);
	CHECK(std::get<double>(partial.items[0].value) == Catch::Approx(10.0));

	const agg::QueryResult none = engine.Poll(handle, msr::TimestampNs{30});
	CHECK(none.items[0].status == agg::ItemStatus::NoData);
}

TEST_CASE("QueryEngine TimeHeld uses held sample with empty window interior", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleHold_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 100};
	const agg::QueryHandle handle = RegisterElements_(
		engine, {{.streamId = stream, .stat = agg::MeanStat{.weighting = agg::StatWeighting::TimeHeld}}}, window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{10}, .value = 5.0});
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{100});
	REQUIRE(result.items[0].status == agg::ItemStatus::Partial);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(5.0));
}

TEST_CASE("QueryEngine ReciprocalMean equals scale over Mean", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle =
		RegisterElements_(engine,
						  {{.streamId = stream, .stat = agg::MeanStat{}},
						   {.streamId = stream, .stat = agg::ReciprocalMeanStat{.scale = 1000.0}}},
						  window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 10.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 20.0});
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{300});
	REQUIRE(result.items.size() == 2);
	REQUIRE((result.items[0].status == agg::ItemStatus::Ok || result.items[0].status == agg::ItemStatus::Partial));
	const double mean = std::get<double>(result.items[0].value);
	CHECK(mean == Catch::Approx(15.0));
	CHECK(std::get<double>(result.items[1].value) == Catch::Approx(1000.0 / mean));
}

TEST_CASE("QueryEngine selects active swap chain for frame streams", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	const msr::StreamId swap{2};
	engine.DeclareStream(stream, DoubleFrame_());
	engine.DeclareStream(swap, UInt64Frame_());
	engine.SetSwapchainHandleStream(swap);
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle = RegisterElements_(engine, {{.streamId = stream, .stat = agg::MeanStat{}}}, window);

	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{1}, .streamId = swap, .timestampNs = msr::TimestampNs{100}, .value = (std::uint64_t)9});
	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{1}, .streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 10.0});
	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{2}, .streamId = swap, .timestampNs = msr::TimestampNs{200}, .value = (std::uint64_t)9});
	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{2}, .streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 20.0});

	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{300});
	REQUIRE(result.items.size() == 1);
	CHECK(result.selectedSwapchain == 9);
	REQUIRE((result.items[0].status == agg::ItemStatus::Ok || result.items[0].status == agg::ItemStatus::Partial));
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(15.0));
}

TEST_CASE("QueryEngine gives every frame query the same chain whatever its default window", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	const msr::StreamId swap{2};
	engine.DeclareStream(stream, DoubleFrame_());
	engine.DeclareStream(swap, UInt64Frame_());
	engine.SetSwapchainHandleStream(swap);
	const agg::QueryHandle wide = RegisterElements_(engine, {{.streamId = stream, .stat = agg::MeanStat{}}},
													agg::WindowSpec{.offsetNs = 0, .lengthNs = 1000});
	// The narrow window [290, 300) holds no present, but the chain decision does not depend on the query's window.
	const agg::QueryHandle narrow = RegisterElements_(engine, {{.streamId = stream, .stat = agg::MeanStat{}}},
													  agg::WindowSpec{.offsetNs = 0, .lengthNs = 10});

	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{1}, .streamId = swap, .timestampNs = msr::TimestampNs{100}, .value = (std::uint64_t)9});
	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{1}, .streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 10.0});

	CHECK(engine.Poll(wide, msr::TimestampNs{300}).selectedSwapchain == 9);
	CHECK(engine.Poll(narrow, msr::TimestampNs{300}).selectedSwapchain == 9);
	CHECK(engine.ActiveChainAt(msr::TimestampNs{300}) == 9);
}

TEST_CASE("QueryEngine routes chains only for frame-participation queries", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId telemetry{1};
	const msr::StreamId swap{2};
	const msr::StreamId frame{3};
	engine.DeclareStream(telemetry, DoubleSegment_());
	engine.DeclareStream(swap, UInt64Frame_());
	engine.DeclareStream(frame, DoubleFrame_());
	engine.SetSwapchainHandleStream(swap);
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};

	const agg::QueryHandle telemetryQuery =
		RegisterElements_(engine, {{.streamId = telemetry, .stat = agg::MeanStat{}}}, window);
	CHECK_FALSE(engine.ChainRoutingActive());
	// Handles that arrive while no frame query routes are not recorded.
	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{1}, .streamId = swap, .timestampNs = msr::TimestampNs{100}, .value = (std::uint64_t)9});

	const agg::QueryHandle frameQuery =
		RegisterElements_(engine, {{.streamId = frame, .stat = agg::MeanStat{}}}, window);
	CHECK(engine.ChainRoutingActive());
	CHECK(engine.ChainForGroup(msr::GroupId{1}) == 0);
	engine.OnEvent(msr::StreamEvent{
		.groupId = msr::GroupId{1}, .streamId = swap, .timestampNs = msr::TimestampNs{200}, .value = (std::uint64_t)9});
	CHECK(engine.ChainForGroup(msr::GroupId{1}) == 9);
	CHECK(engine.Poll(frameQuery, msr::TimestampNs{300}).selectedSwapchain == 9);
	CHECK(engine.Poll(telemetryQuery, msr::TimestampNs{300}).selectedSwapchain == 0);

	engine.Unregister(frameQuery);
	CHECK_FALSE(engine.ChainRoutingActive());
}

TEST_CASE("QueryEngine chain routing lease keeps the router active", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	CHECK_FALSE(engine.ChainRoutingActive());
	engine.RetainChainRouting();
	CHECK(engine.ChainRoutingActive());
	engine.ReleaseChainRouting();
	CHECK_FALSE(engine.ChainRoutingActive());
}

TEST_CASE("QueryEngine exact EMA at an offset", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle =
		RegisterElements_(engine, {{.streamId = stream, .stat = agg::EmaStat{.tauNs = tau}}}, window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{0}, .value = 0.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{100});
	const double alpha = 1.0 - std::exp(-100.0 / tau);
	const double expected = alpha * 1.0 + (1.0 - alpha) * 0.0;
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(expected));
}

TEST_CASE("QueryEngine Mode on enum and rejects Mode on doubles", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId enumStream{1};
	engine.DeclareStream(enumStream, EnumSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 100};
	const agg::QueryHandle handle =
		RegisterElements_(engine, {{.streamId = enumStream, .stat = agg::ModeStat{}}}, window);
	engine.OnEvent(
		msr::StreamEvent{.streamId = enumStream, .timestampNs = msr::TimestampNs{10}, .value = (std::int32_t)3});
	engine.OnEvent(
		msr::StreamEvent{.streamId = enumStream, .timestampNs = msr::TimestampNs{20}, .value = (std::int32_t)3});
	engine.OnEvent(
		msr::StreamEvent{.streamId = enumStream, .timestampNs = msr::TimestampNs{30}, .value = (std::int32_t)7});
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{50});
	CHECK(std::get<agg::EnumKey>(result.items[0].value) == 3);

	const msr::StreamId dbl{2};
	engine.DeclareStream(dbl, DoubleSegment_());
	CHECK_THROWS_AS(RegisterElements_(engine, {{.streamId = dbl, .stat = agg::ModeStat{}}}, window),
					std::invalid_argument);
}

TEST_CASE("QueryEngine rejects invalid type combinations at registration", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 100};
	CHECK_THROWS_AS(RegisterElements_(engine, {{.streamId = stream, .stat = agg::AnyStat{}}}, window),
					std::invalid_argument);
	CHECK_THROWS_AS(
		RegisterElements_(
			engine, {{.streamId = stream, .stat = agg::MeanStat{.weighting = agg::StatWeighting::TimeHeld}}}, window),
		std::invalid_argument);
}

TEST_CASE("QueryEngine retains no samples without a registered query", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{10}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{20}, .value = 2.0});
	CHECK(engine.RetainedSampleCount(stream) == 0u);

	// Samples that arrived before registration were never stored, so the first poll has no series.
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 100};
	const agg::QueryHandle handle = RegisterElements_(engine, {{.streamId = stream, .stat = agg::MeanStat{}}}, window);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{30});
	REQUIRE(result.items.size() == 1);
	CHECK(result.items[0].status == agg::ItemStatus::NoData);
}

TEST_CASE("QueryEngine retains only streams read by a registered query", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId read{1};
	const msr::StreamId unread{2};
	engine.DeclareStream(read, DoubleSegment_());
	engine.DeclareStream(unread, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle = RegisterElements_(engine, {{.streamId = read, .stat = agg::MeanStat{}}}, window);

	for (const std::uint64_t ts : {10u, 20u, 30u}) {
		engine.OnEvent(msr::StreamEvent{.streamId = read, .timestampNs = msr::TimestampNs{ts}, .value = 1.0});
		engine.OnEvent(msr::StreamEvent{.streamId = unread, .timestampNs = msr::TimestampNs{ts}, .value = 1.0});
	}
	CHECK(engine.RetainedSampleCount(read) == 3u);
	CHECK(engine.RetainedSampleCount(unread) == 0u);
	REQUIRE(engine.Poll(handle, msr::TimestampNs{30}).items.size() == 1);
}

TEST_CASE("QueryEngine keeps one buffer per stream shared by its elements", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle = RegisterElements_(
		engine,
		{{.streamId = stream, .stat = agg::MeanStat{}, .window = agg::WindowSpec{.offsetNs = 0, .lengthNs = 100}},
		 {.streamId = stream, .stat = agg::MaxStat{}, .window = agg::WindowSpec{.offsetNs = 0, .lengthNs = 50}}},
		window);

	for (std::uint64_t ts = 10; ts <= 100; ts += 10) {
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{ts}, .value = (double)ts});
	}
	// Largest element span is 100 ns and all ten samples fall inside it; a second buffer would show as 20.
	CHECK(engine.RetainedSampleCount(stream) == 10u);
	REQUIRE(engine.Poll(handle, msr::TimestampNs{100}).items.size() == 2);
}

TEST_CASE("QueryEngine sizes each stream buffer to its largest offset plus length", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId wide{1};
	const msr::StreamId narrow{2};
	engine.DeclareStream(wide, DoubleSegment_());
	engine.DeclareStream(narrow, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle = RegisterElements_(
		engine,
		{{.streamId = wide, .stat = agg::MeanStat{}, .window = agg::WindowSpec{.offsetNs = 0, .lengthNs = 50}},
		 {.streamId = wide, .stat = agg::MeanStat{}, .window = agg::WindowSpec{.offsetNs = 200, .lengthNs = 100}},
		 {.streamId = narrow, .stat = agg::MeanStat{}, .window = agg::WindowSpec{.offsetNs = 0, .lengthNs = 50}}},
		window);

	for (std::uint64_t ts = 100; ts <= 900; ts += 100) {
		engine.OnEvent(msr::StreamEvent{.streamId = wide, .timestampNs = msr::TimestampNs{ts}, .value = 1.0});
		engine.OnEvent(msr::StreamEvent{.streamId = narrow, .timestampNs = msr::TimestampNs{ts}, .value = 1.0});
	}
	// wide keeps max(0 + 50, 200 + 100) = 300 ns back from 900: samples 600..900. narrow keeps 50 ns: only 900.
	CHECK(engine.RetainedSampleCount(wide) == 4u);
	CHECK(engine.RetainedSampleCount(narrow) == 1u);
	REQUIRE(engine.Poll(handle, msr::TimestampNs{900}).items.size() == 3);
}

TEST_CASE("QueryEngine Unregister drops buffers of streams no longer read", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle = RegisterElements_(engine, {{.streamId = stream, .stat = agg::MeanStat{}}}, window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{10}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{20}, .value = 2.0});
	REQUIRE(engine.RetainedSampleCount(stream) == 2u);

	engine.Unregister(handle);
	CHECK(engine.RetainedSampleCount(stream) == 0u);
}

TEST_CASE("QueryEngine EMA-only stream keeps no raw samples and no pending samples at zero offset",
		  "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle =
		RegisterElements_(engine, {{.streamId = stream, .stat = agg::EmaStat{.tauNs = 100.0}}}, window);
	for (const std::uint64_t ts : {0u, 100u, 200u}) {
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{ts}, .value = 1.0});
	}
	CHECK(engine.RetainedSampleCount(stream) == 0u);
	// Offset 0 folds every sample on arrival, so nothing waits in the pending buffer.
	CHECK(engine.RetainedEmaPendingCount(stream) == 0u);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{200});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(1.0));
}

TEST_CASE("QueryEngine EMA pending holds samples newer than newest minus offset", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle = RegisterElements_(engine,
													  {{.streamId = stream,
														.stat = agg::EmaStat{.tauNs = tau},
														.window = agg::WindowSpec{.offsetNs = 500, .lengthNs = 1}}},
													  window);
	std::vector<std::pair<std::uint64_t, double>> samples;
	for (std::uint64_t ts = 100; ts <= 1000; ts += 100) {
		const double value = (ts / 100) % 2 == 0 ? 1.0 : 0.0;
		samples.emplace_back(ts, value);
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{ts}, .value = value});
	}
	// Newest is 1000 and offset 500: samples 100..500 are folded, 600..1000 (five) stay pending.
	CHECK(engine.RetainedEmaPendingCount(stream) == 5u);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{1000});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	const std::vector<std::pair<std::uint64_t, double>> folded(samples.begin(), samples.begin() + 5);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(EmaOver_(folded, tau)));
}

TEST_CASE("QueryEngine EMA folds on arrival and poll holds the folded value", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle = RegisterElements_(engine,
													  {{.streamId = stream,
														.stat = agg::EmaStat{.tauNs = tau},
														.window = agg::WindowSpec{.offsetNs = 100, .lengthNs = 1}}},
													  window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{0}, .value = 0.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 0.0});

	// Samples at or before newest - 100 = 100 are folded: ema = a after 0 and 100. Only 200 stays pending.
	const double a = 1.0 - std::exp(-100.0 / tau);
	CHECK(engine.RetainedEmaPendingCount(stream) == 1u);
	// The poll time does not change the value; polls never fold.
	for (const std::uint64_t nowNs : {0u, 200u, 10000u}) {
		const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{nowNs});
		REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
		CHECK(std::get<double>(result.items[0].value) == Catch::Approx(a));
	}
	CHECK(engine.RetainedEmaPendingCount(stream) == 1u);

	// Sample 300 folds 200: ema = (1 - a) * a.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{300}, .value = 0.0});
	const agg::QueryResult after = engine.Poll(handle, msr::TimestampNs{300});
	REQUIRE(after.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(after.items[0].value) == Catch::Approx((1.0 - a) * a));
}

TEST_CASE("QueryEngine EMA matches the closed-form recurrence over several samples", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle =
		RegisterElements_(engine, {{.streamId = stream, .stat = agg::EmaStat{.tauNs = tau}}}, window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{0}, .value = 0.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 0.0});

	// ema0 = 0, ema1 = a, ema2 = (1 - a) * a with a = 1 - exp(-100 / tau).
	const double a = 1.0 - std::exp(-100.0 / tau);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{200});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx((1.0 - a) * a));
}

TEST_CASE("QueryEngine EMA returns NoData until the first sample folds", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle = RegisterElements_(engine,
													  {{.streamId = stream,
														.stat = agg::EmaStat{.tauNs = 100.0},
														.window = agg::WindowSpec{.offsetNs = 100, .lengthNs = 1}}},
													  window);
	// Sample 100 is not yet at or before newest - 100, so it waits in the pending buffer.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	CHECK(engine.Poll(handle, msr::TimestampNs{100}).items[0].status == agg::ItemStatus::NoData);
	CHECK(engine.Poll(handle, msr::TimestampNs{1000}).items[0].status == agg::ItemStatus::NoData);

	// Sample 250 makes sample 100 foldable (100 <= 250 - 100).
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{250}, .value = 0.0});
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{250});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(1.0));
}

TEST_CASE("QueryEngine EMA discards out-of-order samples older than the last folded one", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle =
		RegisterElements_(engine, {{.streamId = stream, .stat = agg::EmaStat{.tauNs = tau}}}, window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 0.0});
	// 150 is older than the folded 200, so it cannot join the recurrence.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{150}, .value = 9.0});

	CHECK(engine.EmaDiscardedSampleCount(stream) == 1u);
	CHECK(engine.RetainedEmaPendingCount(stream) == 0u);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{200});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(EmaOver_({{100u, 1.0}, {200u, 0.0}}, tau)));
}

TEST_CASE("QueryEngine EMA places a late sample in timestamp order before newer pending samples",
		  "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle = RegisterElements_(engine,
													  {{.streamId = stream,
														.stat = agg::EmaStat{.tauNs = tau},
														.window = agg::WindowSpec{.offsetNs = 150, .lengthNs = 1}}},
													  window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{300}, .value = 0.0});
	// 100 is folded (100 <= 300 - 150). 200 is newer than lastFolded (100), so it is accepted and inserted
	// before 300 rather than after it.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 0.5});
	CHECK(engine.EmaDiscardedSampleCount(stream) == 0u);
	CHECK(engine.RetainedEmaPendingCount(stream) == 2u);

	// Sample 400 folds 200 (200 <= 400 - 150) and leaves 300 and 400 pending.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{400}, .value = 0.0});
	CHECK(engine.RetainedEmaPendingCount(stream) == 2u);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{400});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(EmaOver_({{100u, 1.0}, {200u, 0.5}}, tau)));
}

TEST_CASE("QueryEngine EMA discards out-of-order samples per state", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	const agg::QueryHandle handle = RegisterElements_(engine,
													  {{.streamId = stream, .stat = agg::EmaStat{.tauNs = tau}},
													   {.streamId = stream,
														.stat = agg::EmaStat{.tauNs = tau},
														.window = agg::WindowSpec{.offsetNs = 500, .lengthNs = 1}}},
													  window);
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 0.0});
	// Offset 0 has folded 200, so 150 is discarded there. Offset 500 has folded nothing, so it keeps 150.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{150}, .value = 0.5});

	CHECK(engine.EmaDiscardedSampleCount(stream) == 1u);
	CHECK(engine.RetainedEmaPendingCount(stream) == 3u);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{200});
	REQUIRE(result.items.size() == 2);
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(EmaOver_({{100u, 1.0}, {200u, 0.0}}, tau)));
	CHECK(result.items[1].status == agg::ItemStatus::NoData);
}

TEST_CASE("QueryEngine EMA caps pending samples at kMaxSamplesPerSeries by folding the oldest",
		  "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const double tau = 100.0;
	// An offset far beyond the feed never folds by time, so only the cap can fold samples.
	const std::int64_t hugeOffsetNs = 1'000'000'000'000;
	const agg::QueryHandle handle =
		RegisterElements_(engine,
						  {{.streamId = stream,
							.stat = agg::EmaStat{.tauNs = tau},
							.window = agg::WindowSpec{.offsetNs = hugeOffsetNs, .lengthNs = 1}}},
						  window);
	const std::size_t cap = agg::QueryEngine::kMaxSamplesPerSeries;
	const std::size_t total = cap + 10;
	std::vector<std::pair<std::uint64_t, double>> samples;
	for (std::size_t i = 0; i < total; ++i) {
		const std::uint64_t ts = 100u * i;
		const double value = i % 2 == 0 ? 1.0 : 0.0;
		samples.emplace_back(ts, value);
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{ts}, .value = value});
	}
	// The first ten samples were forced out, so the pending buffer holds exactly the cap.
	CHECK(engine.RetainedEmaPendingCount(stream) == cap);
	CHECK(engine.EmaDiscardedSampleCount(stream) == 0u);
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{100u * total});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	const std::vector<std::pair<std::uint64_t, double>> forced(samples.begin(), samples.begin() + 10);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(EmaOver_(forced, tau)));
}

TEST_CASE("QueryEngine EMA ignores window length", "[unit][ci][aggregation]")
{
	const msr::StreamId stream{1};
	const double tau = 100.0;
	auto run = [&](std::int64_t lengthNs) {
		agg::QueryEngine engine;
		engine.DeclareStream(stream, DoubleSegment_());
		const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
		const agg::QueryHandle handle =
			RegisterElements_(engine,
							  {{.streamId = stream,
								.stat = agg::EmaStat{.tauNs = tau},
								.window = agg::WindowSpec{.offsetNs = 0, .lengthNs = lengthNs}}},
							  window);
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{0}, .value = 0.0});
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 1.0});
		return engine.Poll(handle, msr::TimestampNs{100}).items[0];
	};
	const agg::QueryItem narrow = run(1);
	const agg::QueryItem wide = run(100000);
	REQUIRE(narrow.status == agg::ItemStatus::Ok);
	REQUIRE(wide.status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(narrow.value) == Catch::Approx(std::get<double>(wide.value)));
}

TEST_CASE("QueryEngine EMA elements with equal tau and offset share one state", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::WindowSpec shared{.offsetNs = 500, .lengthNs = 1};
	const agg::QueryHandle handle =
		RegisterElements_(engine,
						  {{.streamId = stream, .stat = agg::EmaStat{.tauNs = 100.0}, .window = shared},
						   {.streamId = stream, .stat = agg::EmaStat{.tauNs = 100.0}, .window = shared}},
						  window);
	for (std::uint64_t ts = 0; ts <= 200; ts += 100) {
		engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{ts}, .value = 1.0});
	}
	// One state holds the three samples pending (none is 500 older than newest); two states would hold six.
	CHECK(engine.RetainedEmaPendingCount(stream) == 3u);
	REQUIRE(engine.Poll(handle, msr::TimestampNs{200}).items.size() == 2);
}

TEST_CASE("QueryEngine EMA starts at the first sample after registration", "[unit][ci][aggregation]")
{
	agg::QueryEngine engine;
	const msr::StreamId stream{1};
	engine.DeclareStream(stream, DoubleSegment_());
	// Samples before registration are not stored, so the EMA starts from the first sample afterwards.
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{0}, .value = 9.0});
	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{100}, .value = 9.0});

	const agg::WindowSpec window{.offsetNs = 0, .lengthNs = 1000};
	const agg::QueryHandle handle =
		RegisterElements_(engine, {{.streamId = stream, .stat = agg::EmaStat{.tauNs = 100.0}}}, window);
	CHECK(engine.Poll(handle, msr::TimestampNs{100}).items[0].status == agg::ItemStatus::NoData);

	engine.OnEvent(msr::StreamEvent{.streamId = stream, .timestampNs = msr::TimestampNs{200}, .value = 5.0});
	const agg::QueryResult result = engine.Poll(handle, msr::TimestampNs{200});
	REQUIRE(result.items[0].status == agg::ItemStatus::Ok);
	CHECK(std::get<double>(result.items[0].value) == Catch::Approx(5.0));
}

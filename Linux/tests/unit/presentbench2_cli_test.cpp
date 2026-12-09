// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/CliOptions.h>

#include <catch2/catch_test_macros.hpp>
#include <stdexcept>

TEST_CASE("presentbench2 default Options ToConfig", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::cli::Options opts;
	const pb2::BenchConfig cfg = opts.ToConfig();
	REQUIRE(cfg.wsi == pb2::WsiBackend::Auto);
	REQUIRE(cfg.swap.vkMode == pb2::VkPresentMode::ImmediateKhr);
	REQUIRE(cfg.frameSleepMs == 10u);
	REQUIRE(cfg.framesInFlight == 2u);
	REQUIRE_FALSE(cfg.frameCount.has_value());
	REQUIRE_FALSE(cfg.durationSeconds.has_value());
}

TEST_CASE("presentbench2 parse wsi and present mode tokens", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	REQUIRE(pb2::cli::ParseWsiToken("wayland") == pb2::WsiBackend::Wayland);
	REQUIRE(pb2::cli::ParseWsiToken("xcb") == pb2::WsiBackend::Xcb);
	REQUIRE(pb2::cli::ParsePresentModeToken("fifo") == pb2::VkPresentMode::FifoKhr);
	REQUIRE(pb2::cli::ParsePresentModeToken("fifo-relaxed") == pb2::VkPresentMode::FifoRelaxedKhr);
	REQUIRE_THROWS_AS(pb2::cli::ParseWsiToken("mir"), std::invalid_argument);
	REQUIRE_THROWS_AS(pb2::cli::ParsePresentModeToken("fifo_relaxed"), std::invalid_argument);
}

TEST_CASE("presentbench2 CLI preserves an explicitly selected device", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const char* argv[] = {"presentbench2", "--device", "3"};
	REQUIRE_FALSE(pb2::cli::Options::Init(3, argv, true).has_value());

	const pb2::BenchConfig config = pb2::cli::Options::Get().ToConfig();
	REQUIRE(config.deviceIndex == 3u);
}

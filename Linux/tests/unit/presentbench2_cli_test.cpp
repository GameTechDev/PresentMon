// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/CliOptions.h>
#include <PresentBench2/wsi/BenchWindow.h>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

namespace {
/// Re-parses every option this file sets back to its default. Options is a process-wide singleton that keeps values
/// from earlier parses, so each case resets it on entry and again on exit; no case depends on what ran before it.
class OptionsDefaults
{
public:
	/// Resets the singleton to defaults on entry and requires the reset to parse.
	OptionsDefaults()
	{
		namespace pb2 = pmon::lin::pb2;
		REQUIRE_FALSE(pb2::cli::Options::Init((int)Defaults_().size(), Defaults_().data(), true).has_value());
	}
	/// Resets the singleton to defaults on exit. Init is noexcept, so this is safe in a destructor.
	~OptionsDefaults()
	{
		namespace pb2 = pmon::lin::pb2;
		(void)pb2::cli::Options::Init((int)Defaults_().size(), Defaults_().data(), true);
	}

	OptionsDefaults(const OptionsDefaults&) = delete;
	OptionsDefaults& operator=(const OptionsDefaults&) = delete;
private:
	/// Every value option at its default, so the reset overrides whatever an earlier parse left behind. CLI11 keeps
	/// values for options omitted from argv. Flags (--enable-validation-layer and similar) are not set by any case.
	static std::span<const char* const> Defaults_()
	{
		static const char* const argv[] = {"presentbench2",
										   "--wsi",
										   "auto",
										   "--device",
										   "0",
										   "--log",
										   "",
										   "--frame-sleep",
										   "10",
										   "--frame-count",
										   "0",
										   "--duration-s",
										   "0",
										   "--frames-in-flight",
										   "2",
										   "--spike-period-ms",
										   "0",
										   "--spike-ms",
										   "0",
										   "--width",
										   "1280",
										   "--height",
										   "720",
										   "--buffer-count",
										   "3",
										   "--vk-mode",
										   "immediate",
										   "--clears-per-frame",
										   "1",
										   "--cpu-busy-ms",
										   "0",
										   "--gpu-load",
										   "0",
										   "--draw-calls",
										   "1",
										   "--submissions",
										   "1",
										   "--result-json",
										   ""};
		return argv;
	}
};
} // namespace

TEST_CASE("presentbench2 default Options ToConfig", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const OptionsDefaults defaults;
	const pb2::BenchConfig cfg = pb2::cli::Options::Get().ToConfig();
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
	const OptionsDefaults defaults;
	const char* argv[] = {"presentbench2", "--device", "3"};
	REQUIRE_FALSE(pb2::cli::Options::Init(3, argv, true).has_value());

	const pb2::BenchConfig config = pb2::cli::Options::Get().ToConfig();
	REQUIRE(config.deviceIndex == 3u);
}

TEST_CASE("presentbench2 work defaults are one draw in one submission", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const OptionsDefaults defaults;
	const pb2::BenchConfig cfg = pb2::cli::Options::Get().ToConfig();
	REQUIRE(cfg.workload.drawCalls == 1u);
	REQUIRE(cfg.workload.submissions == 1u);
}

TEST_CASE("presentbench2 CLI carries draw calls and submissions", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const OptionsDefaults defaults;
	const char* argv[] = {"presentbench2", "--draw-calls", "64", "--submissions", "4"};
	REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());

	const pb2::BenchConfig config = pb2::cli::Options::Get().ToConfig();
	REQUIRE(config.workload.drawCalls == 64u);
	REQUIRE(config.workload.submissions == 4u);
}

TEST_CASE("presentbench2 CLI rejects more submissions than draw calls", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const OptionsDefaults defaults;
	const char* argv[] = {"presentbench2", "--draw-calls", "2", "--submissions", "3"};
	REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());

	REQUIRE_THROWS_AS(pb2::cli::Options::Get().ToConfig(), std::invalid_argument);
}

TEST_CASE("presentbench2 spike options map to the config and default off", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const OptionsDefaults defaults;
	REQUIRE(pb2::cli::Options::Get().ToConfig().spikePeriodMs == 0u);

	const char* argv[] = {"presentbench2", "--spike-period-ms", "2000", "--spike-ms", "30"};
	REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());
	const pb2::BenchConfig config = pb2::cli::Options::Get().ToConfig();
	REQUIRE(config.spikePeriodMs == 2000u);
	REQUIRE(config.spikeFrameMs == 30u);
	REQUIRE(config.frameSleepMs == 10u);
}

TEST_CASE("presentbench2 rejects invalid spike option combinations", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const OptionsDefaults defaults;
	// Each case states its spike flags explicitly; OptionsDefaults restores every other option between cases.
	{
		const char* argv[] = {"presentbench2", "--spike-period-ms", "2000", "--spike-ms", "0"};
		REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());
		REQUIRE_THROWS_AS(pb2::cli::Options::Get().ToConfig(), std::invalid_argument);
	}
	{
		const char* argv[] = {"presentbench2", "--spike-period-ms", "0", "--spike-ms", "30"};
		REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());
		REQUIRE_THROWS_AS(pb2::cli::Options::Get().ToConfig(), std::invalid_argument);
	}
	{
		const char* argv[] = {"presentbench2", "--spike-period-ms", "2000", "--spike-ms", "10"};
		REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());
		REQUIRE_THROWS_AS(pb2::cli::Options::Get().ToConfig(), std::invalid_argument);
	}
	{
		const char* argv[] = {"presentbench2", "--spike-period-ms", "20", "--spike-ms", "30"};
		REQUIRE_FALSE(pb2::cli::Options::Init(5, argv, true).has_value());
		REQUIRE_THROWS_AS(pb2::cli::Options::Get().ToConfig(), std::invalid_argument);
	}
	{
		const char* argv[] = {"presentbench2", "--frame-sleep", "0", "--spike-period-ms", "2000", "--spike-ms", "30"};
		REQUIRE_FALSE(pb2::cli::Options::Init(7, argv, true).has_value());
		REQUIRE_THROWS_AS(pb2::cli::Options::Get().ToConfig(), std::invalid_argument);
	}
}

namespace {
/// Sets or clears one environment variable for the lifetime of the object and restores the previous value on exit.
class ScopedEnv
{
public:
	/// Records the current value of `name`, then sets it to `value` (or clears it when `value` is null).
	ScopedEnv(const char* name, const char* value)
		: name_(name)
	{
		if (const char* previous = std::getenv(name); previous != nullptr) {
			previous_ = previous;
		}
		Apply_(value);
	}
	/// Restores the variable to the value recorded at construction.
	~ScopedEnv() { Apply_(previous_ ? previous_->c_str() : nullptr); }
	ScopedEnv(const ScopedEnv&) = delete;
	ScopedEnv& operator=(const ScopedEnv&) = delete;
private:
	/// Sets `value` or unsets the variable when `value` is null.
	void Apply_(const char* value) const
	{
		if (value != nullptr) {
			(void)setenv(name_, value, 1);
		} else {
			(void)unsetenv(name_);
		}
	}

	/// Variable name, a string literal owned by the caller.
	const char* name_;
	/// Value recorded at construction; unset when the variable was absent.
	std::optional<std::string> previous_;
};
} // namespace

TEST_CASE("presentbench2 auto window system prefers X11 when DISPLAY is set", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	{
		const ScopedEnv display("DISPLAY", ":0");
		const ScopedEnv wayland("WAYLAND_DISPLAY", "wayland-0");
		REQUIRE(pb2::ResolveWsi(pb2::WsiBackend::Auto) == pb2::WsiBackend::Xcb);
	}
	{
		const ScopedEnv display("DISPLAY", nullptr);
		const ScopedEnv wayland("WAYLAND_DISPLAY", "wayland-0");
		REQUIRE(pb2::ResolveWsi(pb2::WsiBackend::Auto) == pb2::WsiBackend::Wayland);
	}
	{
		const ScopedEnv display("DISPLAY", ":0");
		const ScopedEnv wayland("WAYLAND_DISPLAY", nullptr);
		REQUIRE(pb2::ResolveWsi(pb2::WsiBackend::Auto) == pb2::WsiBackend::Xcb);
	}
	{
		const ScopedEnv display("DISPLAY", nullptr);
		const ScopedEnv wayland("WAYLAND_DISPLAY", nullptr);
		REQUIRE(pb2::ResolveWsi(pb2::WsiBackend::Auto) == pb2::WsiBackend::Xcb);
	}
	{
		const ScopedEnv display("DISPLAY", ":0");
		const ScopedEnv wayland("WAYLAND_DISPLAY", "wayland-0");
		REQUIRE(pb2::ResolveWsi(pb2::WsiBackend::Wayland) == pb2::WsiBackend::Wayland);
		REQUIRE(pb2::ResolveWsi(pb2::WsiBackend::Xcb) == pb2::WsiBackend::Xcb);
	}
}

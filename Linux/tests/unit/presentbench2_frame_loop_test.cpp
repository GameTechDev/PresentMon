// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/Backend.h>
#include <PresentBench2/FrameLoop.h>
#include <PresentBench2/wsi/BenchWindow.h>

#include <catch2/catch_test_macros.hpp>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
class FakeBackend final : public pmon::lin::pb2::IRenderBackend
{
public:
	std::vector<std::string> events;
	bool throwOnRender = false;
	pmon::lin::pb2::VkPresentMode presentMode = pmon::lin::pb2::VkPresentMode::FifoKhr;
	pmon::lin::pb2::VkPresentMode presentModeAfterPresent = pmon::lin::pb2::VkPresentMode::FifoKhr;
	void WaitForFrameSlot() override { events.push_back("WaitForFrameSlot"); }
	void Render(const pmon::lin::pb2::FrameInfo& info) override
	{
		if (throwOnRender) {
			throw std::runtime_error("render failed");
		}
		events.push_back(std::format("Render:{}", info.frameId));
	}
	pmon::lin::pb2::PresentResult Present(const pmon::lin::pb2::FrameInfo& info) override
	{
		events.push_back(std::format("Present:{}", info.frameId));
		presentMode = presentModeAfterPresent;
		return {};
	}
	pmon::lin::pb2::VkPresentMode GetPresentMode() const override { return presentMode; }
};

class FakeWindow final : public pmon::lin::pb2::IBenchWindow
{
public:
	bool ProcessEvents() override { return !close; }
	bool CloseRequested() const override { return close; }
	std::vector<const char*> RequiredInstanceExtensions() const override { return {}; }
	VkSurfaceKHR CreateSurface(VkInstance) override { return VK_NULL_HANDLE; }
	VkExtent2D GetExtent() const override { return {1280, 720}; }
	pmon::lin::pb2::WsiBackend Backend() const override { return pmon::lin::pb2::WsiBackend::Wayland; }
	bool close = false;
};
} // namespace

TEST_CASE("presentbench2 frame loop orders wait render present", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::BenchConfig config;
	config.frameCount = 2;
	config.frameSleepMs = 0;
	FakeBackend backend;
	pb2::RunStatusBoard board;
	FakeWindow window;
	const auto result = pb2::RunFrameLoop(config, window, backend, board);
	REQUIRE(result.ok);
	REQUIRE(result.appFrames == 2u);
	REQUIRE(backend.events.size() >= 4u);
	REQUIRE(backend.events[0] == "WaitForFrameSlot");
	REQUIRE(backend.events[1] == "Render:1");
	REQUIRE(backend.events[2] == "Present:1");
	REQUIRE(backend.events[3] == "WaitForFrameSlot");
	REQUIRE(board.Get().state == pb2::RunState::Completed);
}

TEST_CASE("presentbench2 frame loop records render failure", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::BenchConfig config;
	config.frameCount = 1;
	config.frameSleepMs = 0;
	FakeBackend backend;
	backend.throwOnRender = true;
	pb2::RunStatusBoard board;
	FakeWindow window;
	const auto result = pb2::RunFrameLoop(config, window, backend, board);
	REQUIRE_FALSE(result.ok);
	REQUIRE(board.Get().state == pb2::RunState::Failed);
}

TEST_CASE("presentbench2 frame loop reports backend effective present mode", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::BenchConfig config;
	config.frameCount = 1;
	config.frameSleepMs = 0;
	config.swap.vkMode = pb2::VkPresentMode::ImmediateKhr;
	FakeBackend backend;
	backend.presentMode = pb2::VkPresentMode::MailboxKhr;
	backend.presentModeAfterPresent = pb2::VkPresentMode::FifoKhr;
	pb2::RunStatusBoard board;
	FakeWindow window;

	const auto result = pb2::RunFrameLoop(config, window, backend, board);

	REQUIRE(result.ok);
	REQUIRE(board.Get().presentMode == "fifo");
}

TEST_CASE("presentbench2 frame loop stops on window close", "[ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::BenchConfig config;
	config.frameCount = 100;
	config.frameSleepMs = 0;
	FakeBackend backend;
	pb2::RunStatusBoard board;
	FakeWindow window;
	window.close = true;
	const auto result = pb2::RunFrameLoop(config, window, backend, board);
	REQUIRE(result.ok);
	REQUIRE(result.appFrames == 0u);
}

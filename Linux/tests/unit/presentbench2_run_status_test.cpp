// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/RunStatus.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <fcntl.h>
#include <thread>
#include <unistd.h>

TEST_CASE("presentbench2 status wait observes a completed frame", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::RunStatusBoard board;
	std::jthread updater([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
		board.Update([](pb2::RunStatus& status) { status.appFrames = 3; });
	});

	REQUIRE(board.WaitForFrame(3, 100));
}

TEST_CASE("presentbench2 status wait stops at a terminal state", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	pb2::RunStatusBoard board;
	board.Update([](pb2::RunStatus& status) { status.state = pb2::RunState::Completed; });

	REQUIRE_FALSE(board.WaitForFrame(1, 100));
}

TEST_CASE("presentbench2 status wait stops when quit is requested", "[unit][ci][presentbench2]")
{
	pmon::lin::pb2::RunStatusBoard board;
	board.RequestQuit();

	REQUIRE(board.QuitRequested());
	REQUIRE_FALSE(board.WaitForFrame(1, 100));
}

TEST_CASE("presentbench2 signal quit sets the flag and writes the quit pipe", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	std::array<int, 2> fds{-1, -1};
	REQUIRE(pipe2(fds.data(), O_NONBLOCK | O_CLOEXEC) == 0);
	pb2::RunStatusBoard board;
	board.SetQuitWriteFd(fds[1]);

	board.RequestQuitFromSignal();

	char byte = 0;
	const ssize_t bytesRead = read(fds[0], &byte, 1);
	close(fds[0]);
	close(fds[1]);
	REQUIRE(board.QuitRequested());
	REQUIRE(bytesRead == 1);
	REQUIRE(byte == 1);
}

TEST_CASE("presentbench2 signal quit without a quit pipe only sets the flag", "[unit][ci][presentbench2]")
{
	pmon::lin::pb2::RunStatusBoard board;

	board.RequestQuitFromSignal();

	REQUIRE(board.QuitRequested());
	REQUIRE_FALSE(board.WaitForFrame(1, 100));
}

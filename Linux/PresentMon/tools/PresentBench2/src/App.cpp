// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/App.h>
#include <PresentBench2/Capabilities.h>
#include <PresentBench2/ControlServer.h>
#include <PresentBench2/FrameLoop.h>
#include <PresentBench2/RunStatus.h>
#include <PresentBench2/render/VulkanRenderer.h>
#include <PresentBench2/wsi/BenchWindow.h>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <fstream>
#include <format>
#include <optional>
#include <spdlog/spdlog.h>
#include <stdexcept>

namespace pmon::lin::pb2 {
namespace {
/// Owns the nonblocking pipe used to wake the main thread on control-channel quit.
class QuitPipe
{
public:
	/// Creates both pipe ends with nonblocking and close-on-exec flags.
	QuitPipe()
	{
		if (pipe2(fds_.data(), O_NONBLOCK | O_CLOEXEC) != 0) {
			throw std::runtime_error(std::format("pipe2() for quit event failed: errno={}", errno));
		}
	}

	/// Closes both owned descriptors.
	~QuitPipe()
	{
		::close(fds_[0]);
		::close(fds_[1]);
	}

	QuitPipe(const QuitPipe&) = delete;
	QuitPipe& operator=(const QuitPipe&) = delete;

	/// Returns the read descriptor polled by the main thread.
	[[nodiscard]] int GetReadFd() const { return fds_[0]; }
	/// Returns the write descriptor signaled by RunStatusBoard.
	[[nodiscard]] int GetWriteFd() const { return fds_[1]; }
private:
	/// Owned read and write descriptors.
	std::array<int, 2> fds_ = {-1, -1};
};
} // namespace

App::App(BenchConfig config)
	: config_(std::move(config))
{}

int App::Run()
{
	const WsiBackend resolvedWsi = ResolveWsi(config_.wsi);
	spdlog::info("Starting PresentBench2: wsi={} size={}x{} present_mode={} frame_interval_ms={} frames_in_flight={}",
				 WsiName(resolvedWsi), config_.swap.width, config_.swap.height, PresentModeName(config_.swap.vkMode),
				 config_.frameSleepMs, config_.framesInFlight);

	RunStatusBoard board;
	board.Update([&](RunStatus& s) {
		s.pid = (uint32_t)getpid();
		s.state = RunState::Starting;
		s.wsi = WsiName(resolvedWsi);
	});

	QuitPipe quitPipe;
	board.SetQuitWriteFd(quitPipe.GetWriteFd());

	ControlServer control;
	std::optional<std::string> capabilitiesJson;
	if (config_.enableStdioControl) {
		control.SetHandlers({
			{"ping", [](const std::string&) { return "ping-ok"; }},
			{"status", [&](const std::string&) { return board.GetJson(); }},
			{"capabilities",
			 [&](const std::string&) -> std::string {
				 if (!capabilitiesJson) {
					 capabilitiesJson = CapabilitiesToJson(ProbeCapabilities(config_));
				 }
				 return *capabilitiesJson;
			 }},
			{"wait-for-frame",
			 [&](const std::string& arg) -> std::string {
				 const WaitForFrameRequest request = ParseWaitForFrameRequest(arg);
				 if (!board.WaitForFrame(request.appFrameId, request.timeoutMs)) {
					 const auto st = board.Get();
					 if (st.state == RunState::Failed || st.state == RunState::Completed) {
						 return "error: run ended before frame";
					 }
					 return "error: timeout";
				 }
				 return "wait-for-frame-ok";
			 }},
			{"quit",
			 [&](const std::string&) -> std::string {
				 board.RequestQuit();
				 return "quit-ok";
			 }},
		});
		control.SetDisconnectHandler([&] { board.RequestQuit(); });
		control.StartStdio();
		spdlog::info("Stdio control channel started");
	}

	int exitCode = 0;
	try {
		auto window = CreateBenchWindow(config_);
		spdlog::info("Created fixed-size {} window", WsiName(window->Backend()));
		auto backend = CreateVulkanRenderer(*window, config_);
		spdlog::info("Vulkan renderer initialized; beginning frame loop");
		const auto loopResult = RunFrameLoop(config_, *window, *backend, board);
		exitCode = loopResult.ok ? 0 : 6;
		if (loopResult.ok) {
			spdlog::info("Frame loop completed: app_frames={} presents={}", loopResult.appFrames, loopResult.presents);
		} else {
			spdlog::error("Frame loop failed after {} app frames and {} presents: {}", loopResult.appFrames,
						  loopResult.presents, loopResult.error);
		}
	} catch (const std::exception& ex) {
		board.Update([&](RunStatus& s) {
			s.state = RunState::Failed;
			s.error = ex.what();
		});
		spdlog::error("{}", ex.what());
		exitCode = 6;
	}

	if (!config_.resultJsonPath.empty()) {
		try {
			std::ofstream out(config_.resultJsonPath);
			if (!out) {
				throw std::runtime_error("failed to open result file: " + config_.resultJsonPath);
			}
			out << board.GetJson();
			if (!out) {
				throw std::runtime_error("failed to write result file: " + config_.resultJsonPath);
			}
			spdlog::info("Wrote result JSON to {}", config_.resultJsonPath);
		} catch (const std::exception& ex) {
			board.Update([&](RunStatus& s) {
				s.state = RunState::Failed;
				s.error = ex.what();
			});
			spdlog::error("{}", ex.what());
			exitCode = 6;
		}
	}

	if (config_.enableStdioControl) {
		spdlog::info("Frame run ended; waiting for control-channel quit");
		while (!board.QuitRequested()) {
			pollfd pfd{};
			pfd.fd = quitPipe.GetReadFd();
			pfd.events = POLLIN;
			const int pr = ::poll(&pfd, 1, 50);
			if (pr < 0 && errno != EINTR) {
				spdlog::error("Quit wait poll failed: errno={}", errno);
				exitCode = 6;
				break;
			}
			if (pr > 0 && (pfd.revents & POLLIN)) {
				std::array<char, 8> discard{};
				while (::read(quitPipe.GetReadFd(), discard.data(), discard.size()) > 0) {
				}
				break;
			}
		}
		control.Stop();
		spdlog::info("Stdio control channel stopped");
	}

	spdlog::info("PresentBench2 exiting with code {}", exitCode);
	return exitCode;
}
} // namespace pmon::lin::pb2

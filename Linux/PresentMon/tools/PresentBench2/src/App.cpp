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
#include <signal.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <fstream>
#include <format>
#include <optional>
#include <spdlog/spdlog.h>
#include <stdexcept>

namespace pmon::lin::pb2 {
namespace {
/// Board the quit-signal handler reports to; set only while a SignalQuitScope_ is alive.
std::atomic<RunStatusBoard*> gQuitSignalBoard{nullptr};

/// Quit-signal handler: asks the frame loop to end at its next check, so the renderer and window are destroyed in
/// order and their teardown hooks run. Only async-signal-safe calls are made here.
void OnQuitSignal(int)
{
	const int savedErrno = errno;
	if (RunStatusBoard* board = gQuitSignalBoard.load()) {
		board->RequestQuitFromSignal();
	}
	errno = savedErrno;
}

/// Installs OnQuitSignal for `signal` and keeps the disposition it replaced in `previous`. A signal the parent set
/// to SIG_IGN stays ignored, so a background job keeps its inherited behavior. Returns true when the handler is set.
bool InstallQuitHandler_(const int signal, struct sigaction& previous)
{
	if (sigaction(signal, nullptr, &previous) != 0 || previous.sa_handler == SIG_IGN) {
		return false;
	}
	struct sigaction action{};
	action.sa_handler = OnQuitSignal;
	sigemptyset(&action.sa_mask);
	// No SA_RESTART: a blocking wait returns EINTR, so the frame loop re-checks quit without waiting out its timeout.
	action.sa_flags = 0;
	return sigaction(signal, &action, nullptr) == 0;
}

/// Routes SIGTERM and SIGINT to OnQuitSignal for the lifetime of the object and restores the previous dispositions
/// on destruction. Presentmon ends a direct-mode workload with SIGTERM; an interactive user sends SIGINT.
class SignalQuitScope_
{
public:
	/// Binds the quit signals to `board`, which must outlive this object.
	explicit SignalQuitScope_(RunStatusBoard& board)
	{
		gQuitSignalBoard = &board;
		routed_[0].signal = SIGTERM;
		routed_[1].signal = SIGINT;
		for (Routed_& entry : routed_) {
			entry.installed = InstallQuitHandler_(entry.signal, entry.previous);
		}
	}

	/// Restores the dispositions that were replaced and unbinds the board.
	~SignalQuitScope_()
	{
		for (const Routed_& entry : routed_) {
			if (entry.installed) {
				(void)sigaction(entry.signal, &entry.previous, nullptr);
			}
		}
		gQuitSignalBoard = nullptr;
	}

	SignalQuitScope_(const SignalQuitScope_&) = delete;
	SignalQuitScope_& operator=(const SignalQuitScope_&) = delete;
private:
	/// One routed signal, whether this scope replaced its disposition, and the disposition it replaced.
	struct Routed_
	{
		/// Signal number.
		int signal = 0;
		/// True when this scope installed OnQuitSignal and must restore `previous`.
		bool installed = false;
		/// Disposition in place before this scope.
		struct sigaction previous{};
	};
	/// SIGTERM and SIGINT.
	std::array<Routed_, 2> routed_{};
};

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
	if (config_.spikePeriodMs > 0) {
		spdlog::info("Spike schedule: one {} ms frame every {} ms", config_.spikeFrameMs, config_.spikePeriodMs);
	}

	RunStatusBoard board;
	board.Update([&](RunStatus& s) {
		s.pid = (uint32_t)getpid();
		s.state = RunState::Starting;
		s.wsi = WsiName(resolvedWsi);
	});

	QuitPipe quitPipe;
	board.SetQuitWriteFd(quitPipe.GetWriteFd());
	// Declared after the board and pipe it refers to, so it is destroyed first and restores the signal dispositions.
	SignalQuitScope_ quitSignals(board);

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

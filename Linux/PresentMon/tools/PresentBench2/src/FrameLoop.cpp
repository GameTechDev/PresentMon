// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/FrameLoop.h>
#include <PresentBench2/IntervalWaiter.h>

#include <CommonUtilities/MonotonicClock.h>

#include <chrono>
#include <limits>
#include <optional>
#include <thread>

namespace pmon::lin::pb2 {
using util::MonotonicNowNs;

namespace {
void BusyWaitMs(uint32_t ms)
{
	if (ms == 0) {
		return;
	}
	const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
	while (std::chrono::steady_clock::now() < end) {
		std::this_thread::yield();
	}
}
} // namespace

FrameLoopResult RunFrameLoop(const BenchConfig& config, IBenchWindow& window, IRenderBackend& backend,
							 RunStatusBoard& board)
{
	FrameLoopResult result;
	IntervalWaiter waiter(config.frameSleepMs > 0 ? (config.frameSleepMs / 1000.0) : 0.0, config.coarseFrameWait);
	const int64_t sceneStartNs = MonotonicNowNs();
	const int64_t runStartNs = sceneStartNs;
	const std::optional<int64_t> durationLimitNs =
		config.durationSeconds ? std::optional<int64_t>((int64_t)(*config.durationSeconds * 1'000'000'000.0))
							   : std::nullopt;
	const bool spikesEnabled = config.spikePeriodMs > 0 && config.spikeFrameMs > 0;
	const int64_t spikePeriodNs = (int64_t)config.spikePeriodMs * 1'000'000;
	const int64_t spikeExtraNs = ((int64_t)config.spikeFrameMs - (int64_t)config.frameSleepMs) * 1'000'000;
	int64_t nextSpikeNs = runStartNs + spikePeriodNs;

	board.Update([&](RunStatus& s) {
		s.state = RunState::Running;
		s.wsi = WsiName(window.Backend());
		s.presentMode = PresentModeName(backend.GetPresentMode());
	});

	const uint32_t frameCount = config.frameCount.value_or(std::numeric_limits<uint32_t>::max());
	try {
		for (uint32_t frameIndex = 0; frameIndex < frameCount && !board.QuitRequested(); ++frameIndex) {
			if (durationLimitNs && (MonotonicNowNs() - runStartNs) >= *durationLimitNs) {
				break;
			}
			if (!window.ProcessEvents() || window.CloseRequested()) {
				board.RequestQuit();
				break;
			}

			const uint32_t frameId = frameIndex + 1;
			if (config.frameSleepMs > 0) {
				if (spikesEnabled && TakeDueSpike(MonotonicNowNs(), spikePeriodNs, nextSpikeNs)) {
					waiter.ExtendNext(spikeExtraNs);
				}
				waiter.Wait();
			}

			backend.WaitForFrameSlot();
			BusyWaitMs(config.workload.cpuBusyMs);

			FrameInfo info{};
			info.frameId = frameId;
			info.clears = config.workload.clearsPerFrame;
			info.gpuLoad = config.workload.gpuLoad;
			info.sceneTimeSec = (float)((MonotonicNowNs() - sceneStartNs) / 1'000'000'000.0);

			backend.Render(info);
			const auto presentResult = backend.Present(info);

			++result.appFrames;
			result.presents += presentResult.framesPresented;
			board.Update([&](RunStatus& s) {
				s.appFrames = result.appFrames;
				s.presents = result.presents;
				s.presentMode = PresentModeName(backend.GetPresentMode());
			});
		}
	} catch (const std::exception& ex) {
		result.ok = false;
		result.error = ex.what();
	}

	board.Update([&](RunStatus& s) {
		s.appFrames = result.appFrames;
		s.presents = result.presents;
		s.state = result.ok ? RunState::Completed : RunState::Failed;
		s.error = result.error;
	});
	return result;
}
} // namespace pmon::lin::pb2

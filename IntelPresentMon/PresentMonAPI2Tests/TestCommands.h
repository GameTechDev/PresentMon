#pragma once
#include <map>
#include <set>
#include <optional>
#include <cereal/types/map.hpp>
#include <cereal/types/set.hpp>
#include <cereal/types/optional.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>



namespace pmon::test
{
	namespace service
	{
		struct Status
		{
			// new ipc tracking
			std::set<uint32_t> trackedPids;
			std::set<uint32_t> frameStorePids;
			std::map<uint32_t, std::string> frameSegmentNames;
			uint32_t telemetryPeriodMs;
			std::optional<uint32_t> etwFlushPeriodMs;
			// action transport health: open sessions and acceptors currently posted
			uint32_t actionSessionCount = 0;
			uint32_t actionAcceptorCount = 0;
			// idle memory: telemetry coordinator releases/rebuilds and working set trims so far
			uint32_t telemetryCoordinatorReleases = 0;
			uint32_t telemetryCoordinatorRebuilds = 0;
			uint32_t idleTrims = 0;
			// whether the telemetry coordinator may be released on this system (false when a GPU
			// cannot be identified reliably); empty until telemetry devices are registered
			std::optional<bool> telemetryCoordinatorReleasable;

			template <class Archive>
			void serialize(Archive& ar)
			{
				ar(trackedPids, frameStorePids, frameSegmentNames, telemetryPeriodMs, etwFlushPeriodMs,
					actionSessionCount, actionAcceptorCount,
					telemetryCoordinatorReleases, telemetryCoordinatorRebuilds, idleTrims,
					telemetryCoordinatorReleasable);
			}
		};
	}

	namespace client
	{
		enum class CrashPhase
		{
			SessionOpen = 0,
			QueryRegistered = 1,
			TargetTracked = 2,
			QueryPolling = 3,
		};

		struct Frame
		{
			double receivedTime;
			double cpuStartTime;
			double msBetweenPresents;
			double msUntilDisplayed;
			double msGpuBusy;

			template <class Archive>
			void serialize(Archive& ar)
			{
				ar(receivedTime, cpuStartTime, msBetweenPresents, msUntilDisplayed, msGpuBusy);
			}
		};

		struct FrameResponse
		{
			std::string status;
			std::vector<Frame> frames;

			template <class Archive>
			void serialize(Archive& ar)
			{
				ar(status, frames);
			}
		};
	}
}

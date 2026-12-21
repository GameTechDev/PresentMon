// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "StreamProviderBase.h"
#include <Measurement/IPresentSource.h>
#include <Measurement/StreamEvent.h>

#include <mutex>
#include <optional>
#include <string_view>

namespace pmon::lin::msr::present {
/// API-neutral present stream provider: catalog, static workload pid, and present ingest from an IPresentSource.
class PresentRecorderProvider final : public StreamProviderBase
{
public:
	PresentRecorderProvider();
	~PresentRecorderProvider() override;

	[[nodiscard]] std::string_view ProviderNamespace() const override;
	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid) override;

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																 WorkloadPid) override;

	/// Routes the session's present source into this provider's streams and announces each ingested present on the
	/// session's claim bus.
	void BindSession(const ProviderServices& services) override;
	/// Stops the claim announcements (the coordinator clears the source's present handler).
	void UnbindSession() override;

	/// Routes the source's presents into this provider's streams (null unbinds nothing; the caller clears).
	void BindPresentSource(IPresentSource* source);
	/** Blocks present ingest until the returned lock is released, so binding and sink changes never race the
	 * source thread. Take it before the poll pause and the router's route lock (ingest holds it while emitting
	 * through the router), and never from inside the present handler. */
	[[nodiscard]] std::unique_lock<std::mutex> PauseIngest();
private:
	/// Emits swapchain, start, and time-in-present of one present as one measurement group.
	void IngestPresent_(const PresentSample& present);

	/// Bound source (owned by the session), or null.
	IPresentSource* source_ = nullptr;
	/// Claim bus of the session (owned by the coordinator), or null when unbound. Guarded by ingestMutex_.
	FrameClaimBus* frameClaims_ = nullptr;
	/// Held by IngestPresent_ for the whole ingest and by PauseIngest callers while bindings change.
	std::mutex ingestMutex_;
};
} // namespace pmon::lin::msr::present

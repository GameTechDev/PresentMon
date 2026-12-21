// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/Inspection.h>
#include <InjectedFramework/ModuleServices.h>

#include <Ipc/ClientRuntime.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace pmon::lin::ifr {
/** Process-wide injection runtime: immutable FrameworkConfig, the IPC client with transition logging, module services,
 * and the housekeeping the API core drives explicitly.
 *
 * - There is no observation fan-out: each component adapts the API core's hooks itself and talks to its own
 *   component core (present publisher, overlay session, inspection capture).
 * - Housekeeping calls from the API core arm inspection requests and flush/log Frame counters at context teardown.
 * - Fork: the IPC client resets inherited connections in the child; the runtime itself holds no state a fork
 *   could corrupt.
 * - Exit: Quiesce (registered by QuiesceAtExit) tells components to stop publishing and flushes pending Frame
 *   state.
 *
 * Production leaks the instance (detours may run during static destruction); tests own it. */
class Framework final
{
public:
	/// Creates the IPC client for `config`.
	explicit Framework(FrameworkConfig config);
	/// Releases test-owned framework state.
	~Framework();
	Framework(const Framework&) = delete;
	Framework& operator=(const Framework&) = delete;

	/// Immutable process settings.
	[[nodiscard]] const FrameworkConfig& Config() const { return config_; }
	/// Services handed to modules.
	[[nodiscard]] ModuleServices& Services() { return services_; }
	/// IPC client (composition root and tests only; modules use Services()).
	[[nodiscard]] ipc::ClientRuntime& Transport() { return *client_; }

	/// Stops component publishing (ModuleServices::Quiescing) and flushes pending Frame state; idempotent.
	void Quiesce();
	/// Registers Quiesce of this runtime for process exit (the first registered runtime wins).
	void QuiesceAtExit();
	/// True after Quiesce.
	[[nodiscard]] bool Quiescing() const { return quiescing_.load(std::memory_order_acquire); }

	/// Arms a newly arrived inspection request at this present (before any present-stage work); no-op while
	/// quiescing.
	void OnPresentStarting(const PresentStarting& present);
	/// Flushes the Frame channel and logs its counters at teardown of `context`.
	void OnContextTeardown(ContextId context);
private:
	/// Logs one IPC client transition (rate-limited for drops and receive rejections).
	void OnClientEvent_(const ipc::ClientEvent& event);

	/// Process settings.
	const FrameworkConfig config_;
	/// Set by Quiesce (read by ModuleServices::Quiescing).
	std::atomic<bool> quiescing_{false};
	/// IPC client.
	std::unique_ptr<ipc::ClientRuntime> client_;
	/// Present-correlated inspection over client_.
	InspectionPort inspection_;
	/// Module services view of config_, client_, and inspection_.
	ModuleServices services_;
	/// Drop transitions logged so far.
	std::atomic<uint64_t> dropLogs_{0};
	/// Receive rejections logged so far.
	std::atomic<uint64_t> receiveRejectLogs_{0};
};
} // namespace pmon::lin::ifr

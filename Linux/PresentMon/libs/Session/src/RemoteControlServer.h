// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "RemotePolicy.h"

#include <Ipc/RemoteControl.h>
#include <Ipc/RecorderReactor.h>

#include <nlohmann/json.hpp> // IWYU pragma: keep

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace pmon::lin::ses {
class SessionIpcListener;
} // namespace pmon::lin::ses
namespace pmon::lin::insp {
class InspectionChannelHandler;
} // namespace pmon::lin::insp

namespace pmon::lin::ses {
/** Same-user remote control service: a second presentmon invocation connects here to command this capture. The commands
 * are `snapshot` (the composed image) and `dump` (any inspection sections, agent mode only). `RemotePolicy` decides
 * which sections each request may capture; the service never captures a section the capture was not started to serve.
 */
class RemoteControlServer final : public ipc::IChannelHandler
{
public:
	/// Requests waiting for the request worker before new ones are refused.
	static constexpr std::size_t kMaxQueuedRequests = 4;

	/// Creates the stopped service over `listener` and its required inspection channel; both must outlive it. `policy`
	/// is the capture's policy and is fixed for the service's lifetime.
	RemoteControlServer(SessionIpcListener& listener, insp::InspectionChannelHandler& inspection, RemotePolicy policy);
	/// Stops the listener and request worker.
	~RemoteControlServer() override;
	RemoteControlServer(const RemoteControlServer&) = delete;
	RemoteControlServer& operator=(const RemoteControlServer&) = delete;

	/// Starts the listener and worker and logs the endpoint.
	void Start();
	/// Remote control listener spec (empty before Start).
	[[nodiscard]] std::string SocketSpec() const;

	[[nodiscard]] ipc::ChannelKind Kind() const override { return ipc::ChannelKind::RemoteControl; }
	void OnConnected(const ipc::ConnectionInfo& connection) override;
	[[nodiscard]] bool OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
								ipc::PacketReader& reader) override;
	void OnDisconnected(const ipc::ConnectionInfo& connection) override;
private:
	/// A request waiting for the request worker.
	struct QueuedRequest_
	{
		/// Client connection the answer goes to.
		uint64_t connectionId = 0;
		/// Decoded request.
		ipc::RemoteControlRequest request{};
	};

	/// Serves one decoded request.
	void HandleRequest_(const ipc::ConnectionInfo& connection, const ipc::RemoteControlRequest& request);
	/// Serves queued requests until shutdown.
	void RequestLoop_();
	/// Answers one request with the JSON document (or an error document): decides what it may capture, captures the
	/// granted sections from the locked presenter's next present (blocks for it), and reports the rest unavailable.
	[[nodiscard]] std::string ServeRequest_(const ipc::RemoteControlRequest& request);
	/// Recorder side of the metrics section (frame channel state and the telemetry the overlay shows).
	[[nodiscard]] nlohmann::json RecorderMetricsJson_() const;
	/// Sends `text` as the chunked answer to `requestId`.
	void SendDocument_(uint64_t connectionId, uint64_t requestId, const std::string& text);

	/// Capture IPC listener the documents describe.
	SessionIpcListener& listener_;
	/// Required inspection channel used to capture the locked presenter's next present.
	insp::InspectionChannelHandler& inspection_;
	/// Capture policy every request is decided against; fixed at construction.
	const RemotePolicy policy_;
	/// Remote control listener (stopped explicitly first in the destructor).
	ipc::RecorderReactor reactor_;
	/// Guards every member below. Never held while calling another component or logging.
	mutable std::mutex mutex_;
	/// Requests for the request worker, oldest first.
	std::deque<QueuedRequest_> requests_;
	/// Signals the request worker.
	std::condition_variable requestWake_;
	/// Worker shutdown flag.
	bool stopping_ = false;
	/// True once Start ran.
	bool started_ = false;
	/// Request worker.
	std::thread requestWorker_;
};
} // namespace pmon::lin::ses

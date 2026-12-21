// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/LongText.h>
#include <Ipc/Wire.h>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace pmon::lin::ipc {
/// Remote control channel: client request (RemoteControlRequest).
inline constexpr uint16_t kRemoteControlRequest = 0x0701;
/// Remote control channel: one chunk of a JSON response document (RemoteControlResponseChunk).
inline constexpr uint16_t kRemoteControlResponseChunk = 0x0702;

/// Command a remote control request asks the recorder to run.
enum class RemoteCommand : uint8_t
{
	/// The composed image of the locked presenter's next present, and nothing else.
	Snapshot = 1,
	/// Any selected inspection sections of one present, plus the JSON documents they name.
	Dump = 2,
};

/// Client to recorder: one remote control command.
struct RemoteControlRequest
{
	/// Echoed in every response chunk.
	uint64_t requestId = 0;
	/// Client label for the audit record.
	BoundedString<64> client{};
	/// Absolute directory the recorder writes surface PNGs into.
	LongText artifactDir{};
	/// File name prefix of every file the request writes into `artifactDir` (may be empty; never contains a slash).
	LongText artifactPrefix{};
	/// Command the recorder runs; the policy decides which sections it may capture.
	RemoteCommand command = RemoteCommand::Snapshot;
	/// InspectSection bits the request asks for (0: no capture, so only the manifest is answered).
	uint32_t sections = 0;
	/// True: serve the sections the capture permits and report the rest. False: refuse the whole request when any
	/// requested section is refused.
	bool bestEffort = false;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(requestId, client, artifactDir, artifactPrefix, command, sections, bestEffort);
	}
};

/// Recorder to client: one chunk of the JSON document answering `requestId` (chunks arrive in order).
struct RemoteControlResponseChunk
{
	uint64_t requestId = 0;
	/// 0-based chunk index.
	uint32_t index = 0;
	/// 1 on the final chunk.
	uint8_t last = 0;
	LongText text{};

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(requestId, index, last, text);
	}
};

/// A failed remote control connection or request; the message names the endpoint and the cause.
class RemoteControlError : public std::runtime_error
{
public:
	using std::runtime_error::runtime_error;
};

/// Remote control listener specs (`@pmon/remote/<pid>/<salt>`) of live same-recorder presentmon processes, from
/// /proc/net/unix.
[[nodiscard]] std::vector<std::string> DiscoverRemoteControlEndpoints();

/// Pid text of a remote control spec (`@pmon/remote/<pid>/<salt>`); empty when the spec has another shape.
[[nodiscard]] std::string RemoteControlSpecPidText(const std::string& spec);

/** Blocking remote control client for CLI tools: connects, sends Hello on the RemoteControl channel, and checks
 * Welcome. */
class RemoteControlClient
{
public:
	/// Connects to `socketSpec`; throws RemoteControlError when the listener is missing or rejects this build.
	explicit RemoteControlClient(const std::string& socketSpec, int timeoutMs = 3000);
	~RemoteControlClient();
	RemoteControlClient(const RemoteControlClient&) = delete;
	RemoteControlClient& operator=(const RemoteControlClient&) = delete;

	/// Sends a snapshot `request` and returns the reassembled JSON document; throws RemoteControlError on timeout.
	[[nodiscard]] std::string RequestDocument(const RemoteControlRequest& request, int timeoutMs);
private:
	/// Sends `request`; throws RemoteControlError on failure.
	void Send(const RemoteControlRequest& request);
	/// Next record, or nullopt after `timeoutMs` without one; throws RemoteControlError when the recorder closed the
	/// connection or sent a record that does not decode.
	[[nodiscard]] std::optional<RemoteControlResponseChunk> Receive(int timeoutMs);
	/// Endpoint (for error messages).
	std::string spec_;
	/// Connected socket.
	int fd_ = -1;
	/// Next packet sequence.
	uint64_t sequence_ = 0;
};
} // namespace pmon::lin::ipc

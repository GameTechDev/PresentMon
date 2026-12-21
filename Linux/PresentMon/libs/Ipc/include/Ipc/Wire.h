// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cereal/cereal.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pmon::lin::ipc {
/// First field of every packet ("PMIP" read as a little-endian uint32).
inline constexpr uint32_t kPacketMagic = 0x50494D50;
/// Wire protocol version. Recorder and injected framework must report exactly the same value (no compatibility
/// decoding); bump on any wire-layout or semantic change.
inline constexpr uint32_t kProtocolVersion = 6;

/// Environment variable carrying the recorder listener's abstract socket spec (`@pmon/<pid>/<salt>`).
inline constexpr const char* kIpcSocketEnv = "PMON_IPC_SOCKET";
/// Abstract socket name prefix of the capture listener.
inline constexpr const char* kIpcSocketPrefix = "pmon/";
/// Abstract socket name prefix of the remote control listener.
inline constexpr const char* kRemoteControlSocketPrefix = "pmon/remote/";
/// Test-only: the recorder Frame handler sleeps this many milliseconds after each record (forces client EAGAIN).
inline constexpr const char* kTestIpcStallMsEnv = "PMON_TEST_IPC_STALL_MS";

/// Connection kind named in Hello; the recorder routes a connection to the handler of its kind. Each injected framework
/// opens at most one connection per kind.
enum class ChannelKind : uint16_t
{
	/// Transport records (Hello, Welcome, Dropped) on any connection.
	Connection = 1,
	/// Present and display-timing raw events.
	Frame = 2,
	/// Work submission and association raw events (no producer yet).
	Work = 3,
	/// Draw/dispatch tracing over a shared ring (no producer yet).
	Trace = 4,
	/// Overlay control and telemetry (recorder to injected framework).
	Overlay = 5,
	/// Remote control clients (`presentmon snapshot`) on the separate remote control listener.
	RemoteControl = 7,
	/// Present-correlated inspection (recorder requests; injected framework UI tree, metrics, and surface pixels via
	/// SCM_RIGHTS). The runtime opens it when the inspection module is present and the recorder socket is configured.
	Inspection = 8,
};

/// Stable IPC value of the graphics API a injected framework intercepts (not the native API enum).
enum class GraphicsApi : uint8_t
{
	Unknown = 0,
	Vulkan = 1,
	OpenGl = 2,
};

/// Transport message types (range 0x00xx on every channel).
enum class TransportMessage : uint16_t
{
	/// Framework to recorder, first record on every connection.
	Hello = 0x0001,
	/// Recorder to framework, answer to Hello (accepted or rejected with a reason).
	Welcome = 0x0002,
	/// Framework to recorder, accumulated loss of one stream since the last report.
	Dropped = 0x0003,
};

/// `PacketHeader::flags` bit: the datagram carries several raw events of the header's message type.
inline constexpr uint16_t kPacketFlagBatch = 1u << 0;
/// `PacketHeader::flags` bit: the datagram is a retried drop report, so it carries no sequence and the receiver
/// leaves it out of gap tracking.
inline constexpr uint16_t kPacketFlagUnsequenced = 1u << 1;

/// First object of every datagram. The receiver validates it, dispatches by channel and message type, then
/// decodes the registered payload type from the same archive; the payload must consume the whole datagram.
struct PacketHeader
{
	/// Always kPacketMagic.
	uint32_t magic = kPacketMagic;
	/// Sender's kProtocolVersion.
	uint32_t protocolVersion = kProtocolVersion;
	/// Connection for transport records, otherwise the connection's channel kind.
	ChannelKind channel = ChannelKind::Connection;
	/// Channel-scoped message type (0x00xx transport, higher ranges owned by modules).
	uint16_t messageType = 0;
	/// kPacketFlag* bits.
	uint16_t flags = 0;
	/// Per-connection, per-direction packet sequence assigned by the transport when a send is attempted (dropped
	/// sends leave gaps); 0 with kPacketFlagUnsequenced.
	uint64_t sequence = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(magic, protocolVersion, channel, messageType, flags, sequence);
	}
};

/// Text of at most `N` bytes with a validated length on decode (never allocates while decoding). Longer input is
/// truncated at construction.
template <std::size_t N>
class BoundedString
{
public:
	static_assert(N <= UINT16_MAX, "length is serialized as uint16");
	/// Empty string.
	BoundedString() = default;
	/// Copies up to `N` bytes of `text`.
	explicit BoundedString(const std::string& text)
		: length_((uint16_t)std::min(text.size(), N))
	{
		std::copy_n(text.data(), length_, data_.data());
	}

	/// The stored text.
	[[nodiscard]] std::string Str() const { return std::string(data_.data(), length_); }
	/// Stored length in bytes.
	[[nodiscard]] std::size_t Size() const { return length_; }
	[[nodiscard]] bool operator==(const BoundedString& other) const { return Str() == other.Str(); }

	template <class Archive>
	void save(Archive& archive) const
	{
		archive(length_);
		archive(cereal::binary_data(data_.data(), length_));
	}
	template <class Archive>
	void load(Archive& archive)
	{
		uint16_t length = 0;
		archive(length);
		if (length > N) {
			throw cereal::Exception("bounded string longer than its capacity");
		}
		length_ = length;
		archive(cereal::binary_data(data_.data(), length_));
	}
private:
	/// Bytes in use.
	uint16_t length_ = 0;
	/// Storage (only the first `length_` bytes are meaningful).
	std::array<char, N> data_{};
};

/// Sequence of at most `N` elements with a validated count on decode (the count is checked before any element is
/// decoded, so a hostile count cannot allocate). Elements beyond `N` are dropped by Push.
template <class T, std::size_t N>
class BoundedArray
{
public:
	static_assert(N <= UINT16_MAX, "count is serialized as uint16");
	/// Empty array.
	BoundedArray() = default;

	/// Appends `value`; returns false (and stores nothing) when full.
	bool Push(const T& value)
	{
		if (items_.size() >= N) {
			return false;
		}
		items_.push_back(value);
		return true;
	}
	/// Stored elements.
	[[nodiscard]] const std::vector<T>& Items() const { return items_; }
	/// Stored element count.
	[[nodiscard]] std::size_t Size() const { return items_.size(); }
	/// True when no element is stored.
	[[nodiscard]] bool Empty() const { return items_.empty(); }
	/// Removes all elements.
	void Clear() { items_.clear(); }

	template <class Archive>
	void save(Archive& archive) const
	{
		archive((uint16_t)items_.size());
		for (const T& item : items_) {
			archive(item);
		}
	}
	template <class Archive>
	void load(Archive& archive)
	{
		uint16_t count = 0;
		archive(count);
		if (count > N) {
			throw cereal::Exception("bounded array longer than its capacity");
		}
		items_.clear();
		items_.reserve(count);
		for (uint16_t i = 0; i < count; ++i) {
			T item{};
			archive(item);
			items_.push_back(std::move(item));
		}
	}
private:
	/// Elements in use (never more than `N`).
	std::vector<T> items_;
};

/// Identity of one PresentMon build. Recorder and injected framework must match exactly; `label` is for logs only.
struct BuildIdentity
{
	/// FNV-1a hash of the identity text (version, git sha, dirty flag, configure timestamp, test salt).
	uint64_t hash = 0;
	/// Human-readable identity text, truncated.
	BoundedString<96> label;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(hash, label);
	}
};

/// Framework to recorder, first record on a connection: names the channel kind, API, process, and build.
struct Hello
{
	/// Channel kind the connection serves.
	ChannelKind channel = ChannelKind::Connection;
	/// Graphics API of the injected framework (Unknown for remote control clients).
	GraphicsApi api = GraphicsApi::Unknown;
	/// Process id of the connecting process (the child's own pid after fork).
	uint32_t pid = 0;
	/// Fork generation of the connecting process image (0 in the original process).
	uint32_t forkGeneration = 0;
	/// Random per-process-image injected framework identity shared by all its connections (0 for remote control
	/// clients).
	uint64_t frameworkInstanceId = 0;
	/// Build of the connecting binary.
	BuildIdentity build;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(channel, api, pid, forkGeneration, frameworkInstanceId, build);
	}
};

/// Outcome of a Hello.
enum class WelcomeStatus : uint8_t
{
	Accepted = 0,
	/// Different kProtocolVersion.
	ProtocolMismatch = 1,
	/// Same protocol, different PresentMon build.
	BuildMismatch = 2,
	/// No handler for the channel kind (or the kind is unknown).
	UnknownChannel = 3,
};

/// Recorder to framework, answer to Hello. A rejected connection is closed right after this record.
struct Welcome
{
	/// Accepted or the rejection reason.
	WelcomeStatus status = WelcomeStatus::Accepted;
	/// Recorder process id.
	uint32_t recorderPid = 0;
	/// Recorder-assigned connection id (0 when rejected).
	uint64_t connectionId = 0;
	/// Recorder build, for the client's rejection log.
	BuildIdentity recorderBuild;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(status, recorderPid, connectionId, recorderBuild);
	}
};

/// Framework to recorder: `count` records of `messageType` were dropped (socket full) since the previous report.
struct DroppedReport
{
	/// Message type of the lossy stream.
	uint16_t messageType = 0;
	/// Records lost since the previous report of this stream.
	uint64_t count = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(messageType, count);
	}
};

/// Largest datagram either side may send on `channel` (receivers close a connection that exceeds it).
[[nodiscard]] constexpr std::size_t MaxDatagramBytes(const ChannelKind channel)
{
	switch (channel) {
	case ChannelKind::Connection:
	case ChannelKind::Frame:
	case ChannelKind::Trace:
		return 512;
	case ChannelKind::Overlay:
		return 4096;
	case ChannelKind::Work:
		return 4096;
	case ChannelKind::RemoteControl:
	case ChannelKind::Inspection:
		return 65536;
	}
	return 512;
}

/// True for the declared ChannelKind values.
[[nodiscard]] bool IsKnownChannelKind(ChannelKind channel);
/// Stable lowercase token (`frame`, `overlay`, ...); `unknown` for undeclared values.
[[nodiscard]] const char* ChannelKindToken(ChannelKind channel);
/// Stable lowercase token (`vulkan`, `opengl`, `unknown`).
[[nodiscard]] const char* GraphicsApiToken(GraphicsApi api);
/// Stable lowercase token (`accepted`, `protocol_mismatch`, ...).
[[nodiscard]] const char* WelcomeStatusToken(WelcomeStatus status);
/// This binary's build identity. `testSalt` (test builds only) is appended to the identity text so a
/// deliberately mismatched artifact can be produced from the same tree.
[[nodiscard]] BuildIdentity LocalBuildIdentity(const std::string& testSalt = {});
} // namespace pmon::lin::ipc

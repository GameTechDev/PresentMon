// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/ClientRuntime.h>
#include <Ipc/PacketCodec.h>
#include <Ipc/RawEvent.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace pmon::lin::ipc {
namespace detail {
/// Largest datagram any raw-event delivery class builds.
inline constexpr std::size_t kMaxRawEventDatagramBytes = 4096;
/// Most events one batch datagram carries.
inline constexpr uint32_t kMaxBatchRecords = 64;

/// Per-thread batch being built for one channel and message type (one cereal archive per datagram).
struct BatchWriter
{
	/// Datagram storage.
	std::array<std::byte, kMaxRawEventDatagramBytes> storage{};
	/// Stream state over `storage` (engaged while a batch is open).
	std::optional<FixedOutBuf> buffer;
	std::optional<std::ostream> stream;
	std::optional<cereal::PortableBinaryOutputArchive> archive;
	/// Id of the publisher the open batch belongs to (a batch of another publisher is discarded, never sent).
	uint64_t owner = 0;
	/// Channel and message type of the open batch.
	ChannelKind channel = ChannelKind::Connection;
	uint16_t messageType = 0;
	/// Events appended to the open batch.
	uint32_t count = 0;
	/// Datagram size limit of `channel`.
	std::size_t limit = 0;
	/// True once an append failed to encode (the batch is discarded).
	bool failed = false;
};
} // namespace detail

/// Publisher-lifetime raw-event counters.
struct RawEventCounters
{
	/// Events handed to Emit.
	uint64_t emitted = 0;
	/// Events that were sent, batched, or retained.
	uint64_t accepted = 0;
	/// Events dropped (full socket) or unavailable (no connection). Batched events count as accepted when
	/// appended and here again when their batch is lost.
	uint64_t dropped = 0;
	uint64_t unavailable = 0;
	/// Events that failed to encode (a payload exceeding its channel's datagram limit; a bug).
	uint64_t encodeFailures = 0;
};

/** The only path for injected framework measurement data. `Emit` fills the common RawEventHeader (injected framework
 * instance, API, pid, tid, per-thread producer sequence, monotonic observation time), frames the event in a
 * PacketHeader of its declared channel and message type, serializes with cereal into fixed thread-local storage (no
 * allocation), and applies the type's declared DeliveryClass. Modules never touch sockets, Asio, or cereal archives.
 * Thread-safe. */
class RawEventPublisher
{
public:
	/// Publishes through `runtime` (which owns this publisher).
	explicit RawEventPublisher(ClientRuntime& runtime);
	RawEventPublisher(const RawEventPublisher&) = delete;
	RawEventPublisher& operator=(const RawEventPublisher&) = delete;

	/// Publishes one event according to `RawEventTraits<T>::delivery`.
	template <RawEventType T>
	EmitResult Emit(const T& payload)
	{
		using Traits = RawEventTraits<T>;
		static_assert(Traits::delivery != DeliveryClass::SharedRing, "SharedRing delivery is not implemented yet");
		static_assert(sizeof(RawEventHeader) + sizeof(T) + 64 <= MaxDatagramBytes(Traits::channel),
					  "raw event does not fit its channel's datagram limit");
		counters_.emitted.fetch_add(1, std::memory_order_relaxed);
		if (!runtime_.Configured()) {
			return Count_(EmitResult::Unavailable);
		}
		const RawEventHeader header = MakeHeader_();
		if constexpr (Traits::delivery == DeliveryClass::BatchedLossy) {
			detail::BatchWriter& batch =
				OpenBatch_(Traits::channel, Traits::messageType, sizeof(RawEventHeader) + sizeof(T));
			try {
				(*batch.archive)(header, payload);
				++batch.count;
			} catch (...) {
				batch.failed = true;
			}
			return FinishAppend_(batch);
		} else {
			FlushBatchOn_(Traits::channel);
			const std::span<std::byte> buffer = ThreadBuffer_();
			const PacketHeader packet{
				.channel = Traits::channel,
				.messageType = Traits::messageType,
			};
			const std::size_t size = EncodePacket(buffer, packet, header, payload);
			if (size == 0) {
				counters_.encodeFailures.fetch_add(1, std::memory_order_relaxed);
				return Count_(EmitResult::Unavailable);
			}
			return Count_(runtime_.SendImmediate(Traits::channel, Traits::messageType, buffer.first(size)));
		}
	}

	/// Sends the calling thread's open batch now (a natural API boundary); no-op without one.
	void FlushBatch();
	/// Snapshot of the counters.
	[[nodiscard]] RawEventCounters Counters() const;
private:
	/// Header for an event published now by the calling thread.
	[[nodiscard]] RawEventHeader MakeHeader_();
	/// Sends the calling thread's open batch when it is on `channel`, so a thread's events on one channel arrive
	/// in emit order.
	void FlushBatchOn_(ChannelKind channel);
	/// Calling thread's encode buffer for ImmediateLossy events.
	[[nodiscard]] static std::span<std::byte> ThreadBuffer_();
	/// Calling thread's batch for `channel`/`messageType` with room for `recordBound` more bytes; sends (or
	/// discards) a batch of another type, owner, or without room first.
	[[nodiscard]] detail::BatchWriter& OpenBatch_(ChannelKind channel, uint16_t messageType, std::size_t recordBound);
	/// Counts the appended event and sends the batch when it reached kMaxBatchRecords; returns Batched or the
	/// send outcome.
	[[nodiscard]] EmitResult FinishAppend_(detail::BatchWriter& batch);
	/// Closes the archive of `batch`, sends its datagram, and counts its events as lost when that fails.
	EmitResult SendBatch_(detail::BatchWriter& batch);
	/// Updates the outcome counters of one non-batched event and returns `result`.
	EmitResult Count_(EmitResult result);

	/// Owning runtime.
	ClientRuntime& runtime_;
	/// Process-unique publisher id.
	const uint64_t id_;
	/// Framework instance id of the current fork generation, read from the runtime once per generation (the read
	/// costs a getpid). Stored before `instanceGeneration_`, so a reader that sees the generation sees its id.
	std::atomic<uint64_t> instanceId_{0};
	/// Fork generation plus one that `instanceId_` was read for (0 until the first event).
	std::atomic<uint32_t> instanceGeneration_{0};
	/// Counters behind RawEventCounters.
	struct Atomics_
	{
		std::atomic<uint64_t> emitted{0};
		std::atomic<uint64_t> accepted{0};
		std::atomic<uint64_t> dropped{0};
		std::atomic<uint64_t> unavailable{0};
		std::atomic<uint64_t> encodeFailures{0};
	};
	/// See RawEventCounters.
	Atomics_ counters_;
};
} // namespace pmon::lin::ipc

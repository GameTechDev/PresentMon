// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/Wire.h>

#include <concepts>
#include <cstdint>
#include <type_traits>

namespace pmon::lin::ipc {
/// How RawEventPublisher delivers one event type (declared per type in RawEventTraits).
enum class DeliveryClass : uint8_t
{
	/// Encode into a thread-local buffer and attempt one non-blocking send; a full socket drops and counts.
	ImmediateLossy,
	/// Append to a bounded per-thread batch; send at capacity, on a message-type change, or at Flush.
	BatchedLossy,
	/// Bounded memfd ring (declared for future draw/dispatch tracing; not implemented).
	SharedRing,
};

/// Common prefix of every raw measurement event, filled by RawEventPublisher.
struct RawEventHeader
{
	/// injected framework identity of the producing process image (same value as in its Hello).
	uint64_t frameworkInstanceId = 0;
	/// GraphicsApi value of the producing injected framework.
	uint8_t graphicsApi = 0;
	uint8_t reserved0 = 0;
	uint16_t reserved1 = 0;
	/// Producing process.
	uint32_t pid = 0;
	/// Producing thread (kernel tid).
	uint32_t tid = 0;
	/// Monotonic per producing thread; no ordering across threads.
	uint64_t producerSequence = 0;
	/// CLOCK_MONOTONIC ns when the event was published (payloads may carry more precise source times).
	int64_t observationNs = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(frameworkInstanceId, graphicsApi, reserved0, reserved1, pid, tid, producerSequence, observationNs);
	}
};

/// Per-event-type wire declaration, specialized next to each payload:
/// `channel` (ChannelKind), `messageType` (uint16_t in the module's range), `delivery` (DeliveryClass).
template <class T>
struct RawEventTraits;

/// A payload type with a RawEventTraits specialization. Payloads hold only fixed-size fields so the encoded size
/// is bounded by `sizeof(RawEventHeader) + sizeof(T)`.
template <class T>
concept RawEventType = requires {
	{ RawEventTraits<T>::channel } -> std::convertible_to<ChannelKind>;
	{ RawEventTraits<T>::messageType } -> std::convertible_to<uint16_t>;
	{ RawEventTraits<T>::delivery } -> std::convertible_to<DeliveryClass>;
} && std::is_trivially_copyable_v<T>;

/// Outcome of RawEventPublisher::Emit.
enum class EmitResult : uint8_t
{
	/// The datagram was queued on the socket.
	Sent,
	/// Appended to the thread's batch (sent later).
	Batched,
	/// The socket was full; the event was counted as dropped and will be reported.
	Dropped,
	/// No connection (IPC not configured, connect failed this fork generation, rejected, or peer gone).
	Unavailable,
};

/// Stable lowercase token for an EmitResult.
[[nodiscard]] const char* EmitResultToken(EmitResult result);
} // namespace pmon::lin::ipc

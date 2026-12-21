// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/RawEventPublisher.h>

#include <CommonUtilities/MonotonicClock.h>
#include <CommonUtilities/sys/ForkGeneration.h>

#include <sys/syscall.h>
#include <unistd.h>

namespace pmon::lin::ipc {
using namespace util;

namespace {
/// Source of process-unique publisher ids (0 = no owner).
std::atomic<uint64_t> gNextPublisherId_{1};

/// Calling thread's batch (one open batch per thread at a time).
detail::BatchWriter& ThreadBatch_()
{
	thread_local detail::BatchWriter batch;
	return batch;
}

/// Drops the open batch without sending it.
void ResetBatch_(detail::BatchWriter& batch)
{
	batch.archive.reset();
	batch.stream.reset();
	batch.buffer.reset();
	batch.owner = 0;
	batch.count = 0;
	batch.failed = false;
}
} // namespace

RawEventPublisher::RawEventPublisher(ClientRuntime& runtime)
	: runtime_(runtime)
	, id_(gNextPublisherId_.fetch_add(1, std::memory_order_relaxed))
{}

RawEventHeader RawEventPublisher::MakeHeader_()
{
	/// Identity of the calling thread, refreshed when a fork changes the pid (and tid).
	struct ThreadIdentity_
	{
		uint32_t generationPlusOne = 0;
		uint32_t pid = 0;
		uint32_t tid = 0;
		uint64_t sequence = 0;
	};
	thread_local ThreadIdentity_ identity;
	const uint32_t generation = sys::CurrentForkGeneration();
	if (identity.generationPlusOne != generation + 1) {
		identity = ThreadIdentity_{
			.generationPlusOne = generation + 1,
			.pid = (uint32_t)getpid(),
			.tid = (uint32_t)syscall(SYS_gettid),
			.sequence = 0,
		};
	}
	// The instance id changes only with the fork generation, so it is read again only when the generation moved. Two
	// threads that both read it in a new generation store the same value.
	if (instanceGeneration_.load(std::memory_order_acquire) != generation + 1) {
		instanceId_.store(runtime_.InstanceId(), std::memory_order_relaxed);
		instanceGeneration_.store(generation + 1, std::memory_order_release);
	}
	return RawEventHeader{
		.frameworkInstanceId = instanceId_.load(std::memory_order_relaxed),
		.graphicsApi = (uint8_t)runtime_.Config().api,
		.reserved0 = 0,
		.reserved1 = 0,
		.pid = identity.pid,
		.tid = identity.tid,
		.producerSequence = identity.sequence++,
		.observationNs = MonotonicNowNs(),
	};
}

std::span<std::byte> RawEventPublisher::ThreadBuffer_()
{
	thread_local std::array<std::byte, detail::kMaxRawEventDatagramBytes> buffer{};
	return buffer;
}

detail::BatchWriter& RawEventPublisher::OpenBatch_(const ChannelKind channel, const uint16_t messageType,
												   const std::size_t recordBound)
{
	detail::BatchWriter& batch = ThreadBatch_();
	if (batch.archive) {
		const bool sameStream = batch.owner == id_ && batch.channel == channel && batch.messageType == messageType;
		const bool fits = batch.buffer->Size() + recordBound <= batch.limit;
		if (batch.owner != id_) {
			ResetBatch_(batch);
		} else if (!sameStream || !fits) {
			(void)SendBatch_(batch);
		}
	}
	if (!batch.archive) {
		batch.limit = std::min(MaxDatagramBytes(channel), batch.storage.size());
		batch.buffer.emplace(std::span<std::byte>(batch.storage).first(batch.limit));
		batch.stream.emplace(&*batch.buffer);
		batch.archive.emplace(*batch.stream);
		batch.owner = id_;
		batch.channel = channel;
		batch.messageType = messageType;
		batch.count = 0;
		batch.failed = false;
		try {
			(*batch.archive)(PacketHeader{
				.channel = channel,
				.messageType = messageType,
				.flags = kPacketFlagBatch,
			});
		} catch (...) {
			batch.failed = true;
		}
	}
	return batch;
}

EmitResult RawEventPublisher::FinishAppend_(detail::BatchWriter& batch)
{
	if (batch.failed) {
		// The archive is unusable after a failed write; the batch and this event are lost.
		counters_.encodeFailures.fetch_add(1, std::memory_order_relaxed);
		counters_.dropped.fetch_add(batch.count, std::memory_order_relaxed);
		counters_.unavailable.fetch_add(1, std::memory_order_relaxed);
		ResetBatch_(batch);
		return EmitResult::Unavailable;
	}
	counters_.accepted.fetch_add(1, std::memory_order_relaxed);
	if (batch.count >= detail::kMaxBatchRecords) {
		return SendBatch_(batch);
	}
	return EmitResult::Batched;
}

EmitResult RawEventPublisher::SendBatch_(detail::BatchWriter& batch)
{
	batch.archive.reset();
	const bool encoded = !batch.failed && batch.stream && batch.stream->good() && batch.count > 0;
	const std::size_t size = batch.buffer ? batch.buffer->Size() : 0;
	const uint32_t records = batch.count;
	const ChannelKind channel = batch.channel;
	const uint16_t messageType = batch.messageType;
	ResetBatch_(batch);
	if (!encoded) {
		counters_.dropped.fetch_add(records, std::memory_order_relaxed);
		return EmitResult::Unavailable;
	}
	const EmitResult result =
		runtime_.SendImmediate(channel, messageType, std::span<std::byte>(batch.storage.data(), size), records);
	if (result == EmitResult::Dropped) {
		counters_.dropped.fetch_add(records, std::memory_order_relaxed);
	} else if (result == EmitResult::Unavailable) {
		counters_.unavailable.fetch_add(records, std::memory_order_relaxed);
	}
	return result;
}

void RawEventPublisher::FlushBatch()
{
	detail::BatchWriter& batch = ThreadBatch_();
	if (!batch.archive) {
		return;
	}
	if (batch.owner != id_) {
		ResetBatch_(batch);
		return;
	}
	(void)SendBatch_(batch);
}

void RawEventPublisher::FlushBatchOn_(const ChannelKind channel)
{
	detail::BatchWriter& batch = ThreadBatch_();
	if (batch.archive && batch.owner == id_ && batch.channel == channel) {
		(void)SendBatch_(batch);
	}
}

EmitResult RawEventPublisher::Count_(const EmitResult result)
{
	switch (result) {
	case EmitResult::Sent:
	case EmitResult::Batched:
		counters_.accepted.fetch_add(1, std::memory_order_relaxed);
		break;
	case EmitResult::Dropped:
		counters_.dropped.fetch_add(1, std::memory_order_relaxed);
		break;
	case EmitResult::Unavailable:
		counters_.unavailable.fetch_add(1, std::memory_order_relaxed);
		break;
	}
	return result;
}

RawEventCounters RawEventPublisher::Counters() const
{
	return RawEventCounters{
		.emitted = counters_.emitted.load(std::memory_order_relaxed),
		.accepted = counters_.accepted.load(std::memory_order_relaxed),
		.dropped = counters_.dropped.load(std::memory_order_relaxed),
		.unavailable = counters_.unavailable.load(std::memory_order_relaxed),
		.encodeFailures = counters_.encodeFailures.load(std::memory_order_relaxed),
	};
}
} // namespace pmon::lin::ipc

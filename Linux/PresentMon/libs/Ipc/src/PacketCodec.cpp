// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/PacketCodec.h>

#include <cstring>
#include <format>

namespace pmon::lin::ipc {
namespace detail {
FixedOutBuf::FixedOutBuf(const std::span<std::byte> storage)
{
	char* const begin = reinterpret_cast<char*>(storage.data());
	setp(begin, begin + storage.size());
}

VectorOutBuf::int_type VectorOutBuf::overflow(const int_type ch)
{
	if (!traits_type::eq_int_type(ch, traits_type::eof())) {
		out_.push_back((std::byte)traits_type::to_char_type(ch));
	}
	return traits_type::not_eof(ch);
}

std::streamsize VectorOutBuf::xsputn(const char* const data, const std::streamsize count)
{
	const std::size_t offset = out_.size();
	out_.resize(offset + (std::size_t)count);
	std::memcpy(out_.data() + offset, data, (std::size_t)count);
	return count;
}

FixedInBuf::FixedInBuf(const std::span<const std::byte> storage)
{
	// The get area is read-only in practice; streambuf just has no const-char interface.
	char* const begin = const_cast<char*>(reinterpret_cast<const char*>(storage.data()));
	setg(begin, begin, begin + storage.size());
}
} // namespace detail

PacketReader::PacketReader(const std::span<const std::byte> datagram)
try
	: buffer_(datagram)
	, stream_(&buffer_)
	, archive_(stream_) {
} catch (const cereal::Exception& e) {
	throw DecodeError(std::format("datagram has no archive: {}", e.what()));
}

bool StampPacketSequence(const std::span<std::byte> datagram, const uint64_t sequence) noexcept
{
	try {
		// Decode the header to learn its encoded size, then re-encode it over the same bytes (the encoding of a
		// PacketHeader has a fixed size, so the payload after it is untouched).
		PacketReader reader(datagram);
		PacketHeader header = reader.Read<PacketHeader>();
		const std::size_t headerBytes = datagram.size() - reader.Remaining();
		header.sequence = sequence;
		return EncodePacket(datagram.first(headerBytes), header) == headerBytes;
	} catch (...) {
		return false;
	}
}

void PacketReader::ExpectEnd() const
{
	if (!AtEnd()) {
		throw DecodeError(std::format("{} trailing byte(s) after the payload", Remaining()));
	}
}
} // namespace pmon::lin::ipc

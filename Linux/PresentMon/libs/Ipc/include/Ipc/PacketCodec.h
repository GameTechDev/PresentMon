// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/Wire.h>

#include <cereal/archives/portable_binary.hpp>

#include <cstddef>
#include <istream>
#include <ostream>
#include <span>
#include <stdexcept>
#include <streambuf>
#include <vector>

namespace pmon::lin::ipc {
/// A datagram that does not decode: truncated, trailing bytes, invalid bounded length, or bad framing.
class DecodeError : public std::runtime_error
{
public:
	using std::runtime_error::runtime_error;
};

namespace detail {
/// Output streambuf over caller storage: never allocates; running out of space fails the stream.
class FixedOutBuf : public std::streambuf
{
public:
	/// Writes go to `storage`.
	explicit FixedOutBuf(std::span<std::byte> storage);
	/// Bytes written so far.
	[[nodiscard]] std::size_t Size() const { return (std::size_t)(pptr() - pbase()); }
};

/// Output streambuf appending to a vector (recorder-side encoders without a size bound).
class VectorOutBuf : public std::streambuf
{
public:
	/// Appends to `out`.
	explicit VectorOutBuf(std::vector<std::byte>& out)
		: out_(out)
	{}
protected:
	int_type overflow(int_type ch) override;
	std::streamsize xsputn(const char* data, std::streamsize count) override;
private:
	/// Destination vector (owned by the caller).
	std::vector<std::byte>& out_;
};

/// Input streambuf over a received datagram.
class FixedInBuf : public std::streambuf
{
public:
	/// Reads from `storage` (must outlive the buffer).
	explicit FixedInBuf(std::span<const std::byte> storage);
	/// Bytes not yet consumed.
	[[nodiscard]] std::size_t Remaining() const { return (std::size_t)(egptr() - gptr()); }
};
} // namespace detail

/// Serializes `parts` in order as one cereal portable-binary archive into `out`. Returns the datagram size, or 0
/// when it does not fit. Never allocates: injected framework hot paths encode into fixed thread-local buffers with this.
template <class... Parts>
[[nodiscard]] std::size_t EncodePacket(const std::span<std::byte> out, const Parts&... parts) noexcept
{
	try {
		detail::FixedOutBuf buffer(out);
		std::ostream stream(&buffer);
		{
			cereal::PortableBinaryOutputArchive archive(stream);
			archive(parts...);
		}
		return stream ? buffer.Size() : 0;
	} catch (...) {
		// cereal reports a short write (buffer full) by throwing.
		return 0;
	}
}

/// Recorder-side variant of EncodePacket with no size bound (the caller enforces MaxDatagramBytes).
template <class... Parts>
[[nodiscard]] std::vector<std::byte> EncodePacketToVector(const Parts&... parts)
{
	std::vector<std::byte> bytes;
	detail::VectorOutBuf buffer(bytes);
	std::ostream stream(&buffer);
	{
		cereal::PortableBinaryOutputArchive archive(stream);
		archive(parts...);
	}
	return bytes;
}

/// Rewrites the PacketHeader sequence of an encoded datagram in place (records retried later get the sequence of
/// their actual send). False when the datagram does not start with a decodable PacketHeader.
[[nodiscard]] bool StampPacketSequence(std::span<std::byte> datagram, uint64_t sequence) noexcept;

/// Sequential decoder over one received datagram (one cereal archive). Every failure throws DecodeError; the
/// transport catches it at the connection boundary. Not copyable or movable (the archive points into it).
class PacketReader
{
public:
	/// Opens the archive over `datagram` (must outlive the reader); throws DecodeError when it is empty.
	explicit PacketReader(std::span<const std::byte> datagram);
	/// Rejects temporaries: the archive would point into a buffer freed at the end of the full expression.
	PacketReader(std::vector<std::byte>&&) = delete;
	PacketReader(const PacketReader&) = delete;
	PacketReader& operator=(const PacketReader&) = delete;

	/// Decodes the next object into `value`.
	template <class T>
	void Read(T& value)
	{
		try {
			archive_(value);
		} catch (const cereal::Exception& e) {
			throw DecodeError(e.what());
		}
	}
	/// Decodes and returns the next object.
	template <class T>
	[[nodiscard]] T Read()
	{
		T value{};
		Read(value);
		return value;
	}
	/// True when the whole datagram has been consumed.
	[[nodiscard]] bool AtEnd() const { return buffer_.Remaining() == 0; }
	/// Bytes not yet consumed.
	[[nodiscard]] std::size_t Remaining() const { return buffer_.Remaining(); }
	/// Throws DecodeError when bytes remain (a packet must consume the complete datagram).
	void ExpectEnd() const;
private:
	/// Datagram view.
	detail::FixedInBuf buffer_;
	/// Stream over `buffer_`.
	std::istream stream_;
	/// Archive over `stream_` (reads the endianness tag at construction).
	cereal::PortableBinaryInputArchive archive_;
};
} // namespace pmon::lin::ipc

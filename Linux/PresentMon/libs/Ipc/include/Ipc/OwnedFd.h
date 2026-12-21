// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <unistd.h>

#include <utility>

namespace pmon::lin::ipc {
/// Move-only owner of one file descriptor (closed on destruction; -1 is empty).
class OwnedFd
{
public:
	/// Empty owner.
	OwnedFd() = default;
	/// Takes ownership of `fd` (-1 for none).
	explicit OwnedFd(const int fd)
		: fd_(fd)
	{}
	/// Closes the descriptor.
	~OwnedFd() { Reset(); }
	OwnedFd(OwnedFd&& other) noexcept
		: fd_(std::exchange(other.fd_, -1))
	{}
	OwnedFd& operator=(OwnedFd&& other) noexcept
	{
		if (this != &other) {
			Reset();
			fd_ = std::exchange(other.fd_, -1);
		}
		return *this;
	}
	OwnedFd(const OwnedFd&) = delete;
	OwnedFd& operator=(const OwnedFd&) = delete;

	/// Descriptor value (-1 when empty).
	[[nodiscard]] int Get() const { return fd_; }
	/// True when a descriptor is owned.
	[[nodiscard]] bool Valid() const { return fd_ >= 0; }
	/// Closes the owned descriptor, if any.
	void Reset()
	{
		if (fd_ >= 0) {
			(void)::close(fd_);
			fd_ = -1;
		}
	}
private:
	/// Owned descriptor or -1.
	int fd_ = -1;
};
} // namespace pmon::lin::ipc

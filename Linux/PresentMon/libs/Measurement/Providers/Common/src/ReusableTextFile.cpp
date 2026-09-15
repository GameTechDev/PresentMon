// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "ReusableTextFile.h"

#include <cstddef>
#include <cstdio>
#include <fcntl.h>
#include <optional>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <string>
#include <utility>

namespace pmon::lin::pcom {
ReusableTextFile::~ReusableTextFile() { Close(); }

ReusableTextFile::ReusableTextFile(ReusableTextFile&& other) noexcept
	: fd_(other.fd_)
	, path_(std::move(other.path_))
{
	other.fd_ = -1;
}

ReusableTextFile& ReusableTextFile::operator=(ReusableTextFile&& other) noexcept
{
	if (this != &other) {
		Close();
		fd_ = other.fd_;
		path_ = std::move(other.path_);
		other.fd_ = -1;
	}
	return *this;
}

bool ReusableTextFile::Open(const std::string& path)
{
	if (path_ == path && fd_ >= 0) {
		return true;
	}
	Close();
	const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return false;
	}
	fd_ = fd;
	path_ = path;
	return true;
}

void ReusableTextFile::Close()
{
	if (fd_ >= 0) {
		close(fd_);
		fd_ = -1;
	}
	path_.clear();
}

bool ReusableTextFile::Rewind_() const
{
	if (fd_ < 0) {
		return false;
	}
	return lseek(fd_, 0, SEEK_SET) >= 0;
}

std::optional<std::string> ReusableTextFile::ReadAll()
{
	if (!Rewind_()) {
		return std::nullopt;
	}
	std::string content;
	std::array<char, 4096> buffer{};
	while (true) {
		const ssize_t n = read(fd_, buffer.data(), buffer.size());
		if (n < 0) {
			return std::nullopt;
		}
		if (n == 0) {
			break;
		}
		content.append(buffer.data(), static_cast<std::size_t>(n));
	}
	return content;
}

std::optional<std::string> ReusableTextFile::ReadFirstLine()
{
	if (!Rewind_()) {
		return std::nullopt;
	}
	std::string line;
	std::array<char, 256> buffer{};
	while (true) {
		const ssize_t n = read(fd_, buffer.data(), buffer.size());
		if (n < 0) {
			return std::nullopt;
		}
		if (n == 0) {
			break;
		}
		for (ssize_t i = 0; i < n; ++i) {
			const char ch = buffer[static_cast<std::size_t>(i)];
			if (ch == '\n' || ch == '\r') {
				return line.empty() ? std::nullopt : std::optional{line};
			}
			line.push_back(ch);
		}
	}
	return line.empty() ? std::nullopt : std::optional{line};
}
} // namespace pmon::lin::pcom

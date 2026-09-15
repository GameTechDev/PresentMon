// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string>

namespace pmon::lin::pcom {
class ReusableTextFile
{
public:
	ReusableTextFile() = default;
	~ReusableTextFile();

	ReusableTextFile(const ReusableTextFile&) = delete;
	ReusableTextFile& operator=(const ReusableTextFile&) = delete;
	ReusableTextFile(ReusableTextFile&& other) noexcept;
	ReusableTextFile& operator=(ReusableTextFile&& other) noexcept;

	[[nodiscard]] bool IsOpen() const { return fd_ >= 0; }
	[[nodiscard]] bool Open(const std::string& path);
	void Close();

	/// Reads the full file contents (rewinds fd first). Empty optional on I/O failure.
	[[nodiscard]] std::optional<std::string> ReadAll();
	/// Reads the first line without trailing newline (rewinds fd first).
	[[nodiscard]] std::optional<std::string> ReadFirstLine();
private:
	[[nodiscard]] bool Rewind_() const;

	int fd_ = -1;
	std::string path_;
};
} // namespace pmon::lin::pcom

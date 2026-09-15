// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::pcom {
/// CPU time buckets from /proc/stat (used for utilization deltas).
struct CpuJiffies
{
	/// User-mode jiffies (excluding nice).
	uint64_t user = 0;
	/// Nice-priority user jiffies.
	uint64_t nice = 0;
	/// Kernel-mode jiffies.
	uint64_t system = 0;
	/// Idle CPU jiffies.
	uint64_t idle = 0;
	/// Waiting for I/O jiffies.
	uint64_t iowait = 0;
	/// Hardware IRQ jiffies.
	uint64_t irq = 0;
	/// Software IRQ jiffies.
	uint64_t softirq = 0;
	/// Stolen time (virtualized guest) jiffies.
	uint64_t steal = 0;
};

/// Parses aggregate CPU line from /proc/stat into jiffies buckets.
[[nodiscard]] std::optional<CpuJiffies> ParseProcStatAggregateCpu(const std::string& content);
/// Reads a `Key: value kB` field from /proc/meminfo content.
[[nodiscard]] std::optional<uint64_t> ParseMeminfoKbValue(const std::string& content, const std::string& key);
/// Parses fdinfo memory size strings (supports unit suffixes handled by ParseFdinfoMemoryBytes).
[[nodiscard]] std::optional<uint64_t> ParseFdinfoMemoryBytes(const std::string& value);
/// Parses a single unsigned integer token from proc-style text.
[[nodiscard]] std::optional<uint64_t> ParseUint64Field(const std::string& text);
/// Reads VmRSS from /proc/pid/status content (kilobytes).
[[nodiscard]] std::optional<uint64_t> ParseProcStatusVmRssKb(const std::string& content);
/// Averages `cpu MHz` entries from /proc/cpuinfo content.
[[nodiscard]] std::optional<double> ParseCpuinfoAvgMhz(const std::string& content);
} // namespace pmon::lin::pcom

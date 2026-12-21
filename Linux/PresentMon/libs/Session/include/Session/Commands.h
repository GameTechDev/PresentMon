// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/CaptureSessionConfig.h>

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <iostream>
#include <optional>

namespace pmon::lin::ses {
/// Console capture entry: validate config, spawn supervisor, run until session completes.
void RunCaptureCommand(CaptureSessionConfig config);

struct StreamListCommandOptions
{
	/// When set, write catalog CSV to this path and do not print the table to stdout.
	std::optional<std::filesystem::path> csvOutput;
	/// Include private catalog rows and a visibility column in table/CSV output.
	bool showPrivate = false;
};

/// Print or export the default capture stream catalog (`presentmon list-streams`).
void RunStreamListCommand(const StreamListCommandOptions& options = {}, std::ostream& tableOut = std::cout);

/// `presentmon snapshot` options.
struct SnapshotCommandOptions
{
	/// Output name: the composed image is written as `<outName>_composed.png`, where the directory part is created
	/// when needed. A trailing slash leaves the name empty, so the file is `<dir>/composed.png`.
	std::filesystem::path outName;
};

/// Requests the composed image of the locked presenter's next present and writes `<outName>_composed.png`. Throws
/// SessionError when the endpoint refuses or the image is unavailable; the reason names what to enable.
void RunSnapshotCommand(const SnapshotCommandOptions& options, std::ostream& out);

/// `presentmon dump` options.
struct DumpCommandOptions
{
	/// Output name for the selected items, as for snapshot (`shots/run1` gives `shots/run1_ui-tree.json`).
	std::filesystem::path outName;
	/// InspectSection bits of the items to write (ipc::InspectSection values; zero selects no section).
	uint32_t sections = 0;
	/// Write manifest.json, which lists the files written and the items unavailable with reasons.
	bool manifest = false;
	/// Best effort (`--all`): write what the capture can produce and report the rest, instead of failing.
	bool bestEffort = false;
};

/// Writes the selected items of one present as `<outName>_<item>`: surface PNGs, ui-tree.json, metrics.json, and (when
/// requested) manifest.json. Throws SessionError when nothing is selected, the endpoint refuses, or a strictly
/// requested item is unavailable (after writing the rest).
void RunDumpCommand(const DumpCommandOptions& options, std::ostream& out);
} // namespace pmon::lin::ses

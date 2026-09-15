// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/CaptureSessionConfig.h>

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
} // namespace pmon::lin::ses

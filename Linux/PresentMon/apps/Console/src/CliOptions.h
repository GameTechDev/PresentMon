// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/cli/CliFramework.h>

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::cli {
/// CLI member names match flag stems (camelCase for hyphenated flags; see --outname). Exception: targetName for --name
/// (OptionsBase reserves `name` for the program name).
using util::cli::Flag;
using util::cli::Group;
using util::cli::MutualExclusion;
using util::cli::Option;
using util::cli::Subcommand;

/// pmon command-line options (capture, output, layer, logging).
struct Options : public util::cli::OptionsBase<Options>
{
private:
	Group gGeneral_{this, "General", "Global options"};
public:
	Option<std::string> logLevel{this, "--log-level", "info", "Minimum log level (trace, debug, info, warn, error)"};
	Option<uint32_t> pid{this, "--pid", {}, "PID attach (not supported in Phase 1)"};
	Option<std::string> targetName{this, "--name", {}, "Process name attach (not supported in Phase 1)"};
private:
	Group gCapture_{this, "Capture", "Capture session options"};
public:
	Option<double> duration{this,
							"--duration",
							{},
							"Recording duration in seconds after warmup; mutually exclusive with --stop; default: "
							"until the supervisor exits"};
	Option<double> stop{this,
						"--stop",
						{},
						"Stop capture N seconds after presenter lock-on (SIGTERM supervisor when merged); mutually "
						"exclusive with --duration; must exceed --delay"};
	Option<double> delay{this,
						 "--delay",
						 {},
						 "Warmup seconds after presenter lock-on before recording starts; requires --duration or "
						 "--stop (timed mode only)"};
	Option<std::optional<std::string>> captureHotkey{
		this, "--capture-hotkey", std::nullopt,
		"Toggle capture with a global hotkey (default ctrl+shift+c); optional MOD+MOD+KEY combo",
		[](CLI::Option* o) { o->expected(0, 1); }};
	Flag captureSignals{
		this, "--capture-signals",
		"Toggle capture with SIGUSR1 (kill -USR1 <pid>); mutually exclusive with timed flags and --capture-hotkey"};
	Option<std::string> layerPath{this,
								  "--layer-path",
								  {},
								  "Directory containing libpmon_vulkan_layer.so and manifest (default: "
								  "<presentmon-exe-dir>/vklayer)"};
	Option<std::string> outname{this, "--outname", {}, "Output path prefix; writes <outname>_frames.csv (and related)"};
	Flag summary{this, "--summary", "Write capture summary to <outname>_summary.txt"};
	Flag allColumns{this, "--all-columns",
					"Frame CSV includes every public catalog column (including unavailable streams)"};
	Flag keepFirstFrame{
		this, "--keep-first-frame",
		"Keep the first frame on each swap chain in frame CSV with NA for its between-presents interval"};
	Option<std::string> childCwd{this, "--child-cwd", {}, "Working directory for the spawned child process"};
	Flag noAutokill{this, "--no-autokill",
					"Do not SIGTERM the presenting process (workload pid from layer events) when capture ends"};
	Flag steam{this, "--steam", "Launch Steam with capture env and wait for games (no child command; Ctrl+C to exit)"};
	Option<std::string> layerLog{
		this, "--layer-log", {}, "Layer log destination: stderr, file path, or off (default: stderr)"};
	Option<std::string> layerLogLevel{this, "--layer-log-level", {}, "Layer minimum log level (default: --log-level)"};
	Subcommand listStreams{this, "list-streams", "Print resolved stream catalog and exit"};
	Option<std::string> listStreamsCsv{this, "--csv", {}, "Write catalog as CSV to PATH (no table on stdout)"};
	Flag listStreamsShowPrivate{this, "--show-private", "Include private catalog streams and a visibility column"};

	/// Short program description passed to CLI11 help.
	static constexpr const char* description = "PresentMon performance monitoring for Linux";
	/// Executable name registered with CLI11.
	static constexpr const char* name = "presentmon";
private:
	MutualExclusion targetExclusion_{pid, targetName};
	MutualExclusion timedStopExclusion_{duration, stop};
	MutualExclusion steamChildExclusion_{steam, pid, targetName};
};
} // namespace pmon::lin::cli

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
	Option<std::string> log{this, "--log", "stderr",
							"Recorder log destination: stderr, file path, or off (default: stderr)"};
	Option<std::string> logLevel{this, "--log-level", "info", "Minimum log level (trace, debug, info, warn, error)"};
	Option<std::string> logFormat{this, "--log-format", "text", "Recorder log format (text or jsonl)"};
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
	Option<std::string> frameworkPath{this,
									  "--framework-path",
									  {},
									  "Directory containing libpmon_vulkan_layer.so and manifest (default: "
									  "<presentmon-exe-dir>/vklayer)"};
	Option<std::string> outname{this, "--outname", {}, "Output path prefix; writes <outname>_frames.csv (and related)"};
	Flag summary{this, "--summary", "Write capture summary to <outname>_summary.txt"};
	Flag allColumns{this, "--all-columns",
					"Frame CSV includes every public catalog column (including unavailable streams)"};
	Flag overlay{this, "--overlay",
				 "Draw an in-process performance overlay (frametime, GPU/CPU utilization and temperature) in the "
				 "Vulkan target"};
	Option<std::string> graphicsApi{this, "--graphics-api", "auto",
									"Graphics API injection runtime for the children: auto or vulkan (opengl is not "
									"installed yet)"};
	Flag agentMode{this, "--agent-mode",
				   "Enable every agent facility: the dump command and all inspection sections (UI tree, metrics, "
				   "swapchain, overlay, composed); implies --enable-snapshot"};
	Flag enableSnapshot{this, "--enable-snapshot",
						"Serve same-user snapshot requests only (the composed image); implied by --agent-mode"};
	Flag keepFirstFrame{
		this, "--keep-first-frame",
		"Keep the first frame on each swap chain in frame CSV with NA for its between-presents interval"};
	Option<std::string> childCwd{this, "--child-cwd", {}, "Working directory for the spawned child process"};
	Flag noAutokill{this, "--no-autokill",
					"Do not SIGTERM the presenting process (workload pid from layer events) when capture ends"};
	Flag steam{this, "--steam", "Launch Steam with capture env and wait for games (no child command; Ctrl+C to exit)"};
	Option<std::string> frameworkLog{
		this, "--framework-log", {}, "Framework log destination: stderr, file path, or off (default: stderr)"};
	Option<std::string> frameworkLogLevel{
		this, "--framework-log-level", {}, "Framework minimum log level (default: --log-level)"};
	Option<std::string> frameworkLogFormat{
		this, "--framework-log-format", {}, "Framework log format: text or jsonl (default: --log-format)"};
	Subcommand listStreams{this, "list-streams", "Print resolved stream catalog and exit"};
	Option<std::string> listStreamsCsv{this, "--csv", {}, "Write catalog as CSV to PATH (no table on stdout)"};
	Flag listStreamsShowPrivate{this, "--show-private", "Include private catalog streams and a visibility column"};
	Subcommand snapshot{this, "snapshot",
						"Write the composed image of the next present (composed.png) from a capture started with "
						"--enable-snapshot or --agent-mode"};
	Option<std::string> snapshotOutname{
		this,
		"--outname",
		{},
		"Required output name: composed.png is written as <outname>_composed.png (a trailing / writes composed.png "
		"into a directory)",
		[](CLI::Option* o) { o->required(); }};
	Subcommand dump{this, "dump",
					"Write selected items of one present (surface PNGs, UI tree, metrics, manifest) from a capture "
					"started with --agent-mode; choose items with their flags or --all"};
	Option<std::string> dumpOutname{
		this,
		"--outname",
		{},
		"Required output name for the selected items: <outname>_<item> (a trailing / writes "
		"plain item names into a directory)",
		[](CLI::Option* o) { o->required(); }};
	Flag dumpComposed{this, "--composed", "composed.png: the final presented image (any capture with --agent-mode)"};
	Flag dumpSwapchain{this, "--swapchain", "swapchain.png: the application image before augmentation"};
	Flag dumpOverlayImage{this, "--overlay-image",
						  "overlay.png: the overlay alone on a transparent target (needs --overlay)"};
	Flag dumpUiTree{this, "--ui-tree", "ui-tree.json: the semantic UI tree of the overlay frame (needs --overlay)"};
	Flag dumpMetrics{this, "--metrics", "metrics.json: recorder and overlay metrics (needs --overlay)"};
	Flag dumpManifest{this, "--manifest", "manifest.json: the files written and any items unavailable, with reasons"};
	Flag dumpAll{this, "-a,--all",
				 "Every item above, best effort: items this capture cannot produce are reported as unavailable"};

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

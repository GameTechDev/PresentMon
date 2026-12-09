// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Config.h>

namespace pmon::lin::pb2 {
/// Owns window/renderer lifecycle and drives the frame loop / control server.
class App
{
public:
	explicit App(BenchConfig config);
	/// Runs the bench until completion; returns process exit code.
	[[nodiscard]] int Run();
private:
	/// Immutable run configuration supplied by the CLI.
	BenchConfig config_;
};
} // namespace pmon::lin::pb2

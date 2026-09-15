// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IntelFdinfoGather.h"

#include "PollSourceReadState.h"
#include "ReusableTextFile.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::pcom {
/// Holds open fdinfo readers and merges GPU state on gather (activate through close).
class IntelFdinfoGatherSession
{
public:
	void SetPaths(const std::vector<std::string>& paths);
	void Close();
	[[nodiscard]] std::map<std::string, IntelFdinfoGpuState> Gather();
private:
	void NotePathReadFailure_(std::size_t index, std::string_view message);
	void NotePathReadSuccess_(std::size_t index);

	std::vector<std::string> paths_;
	std::vector<ReusableTextFile> files_;
	std::vector<PollSourceReadState> pathReadState_;
};
} // namespace pmon::lin::pcom

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelFdinfoGatherSession.h"

#include "IntelFdinfoGather.h"
#include "PollSourceReadState.h"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace pmon::lin::pcom {
void IntelFdinfoGatherSession::NotePathReadFailure_(const std::size_t index, const std::string_view message)
{
	if (index >= pathReadState_.size()) {
		pathReadState_.resize(index + 1);
	}
	NotePollSourceReadFailure(pathReadState_[index], message);
}

void IntelFdinfoGatherSession::NotePathReadSuccess_(const std::size_t index)
{
	if (index >= pathReadState_.size()) {
		pathReadState_.resize(index + 1);
	}
	NotePollSourceReadSuccess(pathReadState_[index]);
}

void IntelFdinfoGatherSession::SetPaths(const std::vector<std::string>& paths)
{
	Close();
	paths_ = paths;
	files_.resize(paths_.size());
	pathReadState_.assign(paths_.size(), PollSourceReadState{});
	for (std::size_t i = 0; i < paths_.size(); ++i) {
		if (!files_[i].Open(paths_[i])) {
			NotePathReadFailure_(i, "intel_fdinfo: failed to open '" + paths_[i] + "'");
		}
	}
}

void IntelFdinfoGatherSession::Close()
{
	for (auto& file : files_) {
		file.Close();
	}
	files_.clear();
	paths_.clear();
	pathReadState_.clear();
}

std::map<std::string, IntelFdinfoGpuState> IntelFdinfoGatherSession::Gather()
{
	std::map<std::string, IntelFdinfoGpuState> byBdf;
	for (std::size_t i = 0; i < files_.size(); ++i) {
		auto& file = files_[i];
		if (!file.IsOpen()) {
			continue;
		}
		const auto content = file.ReadAll();
		if (!content) {
			NotePathReadFailure_(i, "intel_fdinfo: failed to read '" + paths_[i] + "'");
			continue;
		}
		NotePathReadSuccess_(i);
		MergeIntelFdinfoText(*content, byBdf);
	}
	return byBdf;
}
} // namespace pmon::lin::pcom

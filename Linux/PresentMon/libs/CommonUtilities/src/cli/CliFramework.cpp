// Copyright (C) 2017-2024 Intel Corporation
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom
// the Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included
// in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
// OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES
// OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
// ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
// OR OTHER DEALINGS IN THE SOFTWARE.
// SPDX-License-Identifier: MIT

#include "CLI/CLI.hpp"
#include <CommonUtilities/Version.h>
#include <CommonUtilities/cli/CliFramework.h>

#include <algorithm>
#include <bits/basic_string.h>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace std::string_literals;

namespace pmon::lin::util::cli {
namespace {
/// Converts a wide CLI11/help string to UTF-8 for console output on Windows builds.
std::string WideToUtf8(const wchar_t* wstr)
{
	if (wstr == nullptr) {
		return {};
	}
	std::mbstate_t state{};
	const wchar_t* src = wstr;
	const std::size_t len = std::wcsrtombs(nullptr, &src, 0, &state);
	if (len == static_cast<std::size_t>(-1)) {
		return {};
	}
	std::string out(len, '\0');
	state = {};
	src = wstr;
	const std::size_t written = std::wcsrtombs(out.data(), &src, len, &state);
	if (written == static_cast<std::size_t>(-1)) {
		return {};
	}
	return out;
}
} // namespace

/// Removes CLI11 "[Option Group: …]" blocks from help text before SUBCOMMANDS.
void StripOptionGroupListFromHelp_(std::string& help)
{
	const std::string kGroup = "[Option Group:";
	const std::string kSub = "SUBCOMMANDS:";

	auto begin = help.begin();
	auto end = help.end();

	// Find start of the first "[Option Group:"
	auto itStart = std::search(begin, end, kGroup.begin(), kGroup.end());
	if (itStart == end) {
		return; // nothing to strip
	}

	// Find the first "SUBCOMMANDS:" after that
	auto itEnd = std::search(itStart, end, kSub.begin(), kSub.end());

	// If not found, erase to end
	if (itEnd == end) {
		help.erase(static_cast<size_t>(itStart - begin));
		return;
	}

	// Trim trailing newlines before the header so we don't leave a blank gap
	auto itTrimEnd = itEnd;
	while (itTrimEnd != itStart) {
		auto prev = itTrimEnd - 1;
		if (*prev == '\n' || *prev == '\r') {
			itTrimEnd = prev;
		} else {
			break;
		}
	}

	help.erase(static_cast<size_t>(itStart - begin), static_cast<size_t>(itTrimEnd - itStart));
}

OptionsContainer::OptionsContainer(const char* description, const char* name)
	: app_{description, name}
{
	struct NoGroupListFormatter : CLI::Formatter
	{
		/// Omits CLI11 option-group listing from help output.
		std::string make_footer(const CLI::App*) const override
		{
			// Suppress entirely
			return "";
		}
	};
	app_.formatter(std::make_shared<NoGroupListFormatter>());
	app_.set_version_flag("-V,--version", FormatVersionOutput());
}
std::string OptionsContainer::GetName() const { return app_.get_name(); }
void OptionsContainer::AddGroup_(std::string name, std::string desc)
{
	activeGroup_ = name;
	if (name.empty()) {
		pCurrentSubcommand_->add_option_group({})->silent();
	} else {
		pCurrentSubcommand_->add_option_group(std::move(name), std::move(desc));
	}
}
CLI::App* OptionsContainer::AddSubcommand_(std::string name, std::string desc)
{
	subcommandNames_.push_back(name);
	pCurrentSubcommand_ = app_.add_subcommand(std::move(name), std::move(desc));
	return pCurrentSubcommand_;
}
void OptionsContainer::Finalize_(int argc, const char* const* argv)
{
	strippedChildArgv_.clear();
	parseArgvStrings_.clear();

	int separatorIndex = -1;
	for (int i = 1; i < argc; ++i) {
		if (argv[i] == "--"s) {
			separatorIndex = i;
			break;
		}
	}

	const bool stripChildArgv = separatorIndex > 0;

	if (stripChildArgv) {
		for (int i = separatorIndex + 1; i < argc; ++i) {
			strippedChildArgv_.emplace_back(argv[i]);
		}
		parseArgvStrings_.reserve(static_cast<std::size_t>(separatorIndex));
		parseArgvStrings_.emplace_back(argv[0]);
		for (int i = 1; i < separatorIndex; ++i) {
			parseArgvStrings_.emplace_back(argv[i]);
		}
		std::vector<const char*> parseArgv;
		parseArgv.reserve(parseArgvStrings_.size());
		for (const auto& s : parseArgvStrings_) {
			parseArgv.push_back(s.c_str());
		}
		app_.parse(static_cast<int>(parseArgv.size()), parseArgv.data());
	} else {
		app_.parse(argc, argv);
	}
	finalized_ = true;
}
int OptionsContainer::Exit_(const CLI::ParseError& e, bool captureDiagnostics)
{
	if (captureDiagnostics) {
		return app_.exit(e, diagnostics_, diagnostics_);
	} else {
		return app_.exit(e);
	}
}
std::string OptionsContainer::GetDiagnostics_() const
{
	auto out = diagnostics_.str();
	StripOptionGroupListFromHelp_(out);
	return out;
}

std::vector<std::string> OptionsContainer::Remaining_() const
{
	if (!strippedChildArgv_.empty()) {
		return strippedChildArgv_;
	}
	return app_.remaining();
}

OptionsContainer::ConvertedNarrowOptions_::ConvertedNarrowOptions_(int argc, const wchar_t* const* wargv)
{
	ownedStrings_.reserve(static_cast<std::size_t>(argc));
	stringPointerArray.reserve(static_cast<std::size_t>(argc));
	for (const auto* pWideStr : std::span{wargv, static_cast<std::size_t>(argc)}) {
		ownedStrings_.push_back(WideToUtf8(pWideStr));
		stringPointerArray.push_back(ownedStrings_.back().data());
	}
}
OptionsContainer::ConvertedNarrowOptions_::~ConvertedNarrowOptions_() = default;
const char* const* OptionsContainer::ConvertedNarrowOptions_::GetRawPointerArray() const
{
	return stringPointerArray.data();
}

Flag::Flag(OptionsContainer* pParent, std::string names, std::string description)
{
	// create the option
	pOption_ = pParent->pCurrentSubcommand_->add_flag(std::move(names), data_, std::move(description));
	// add to active group
	pOption_->group(pParent->activeGroup_);
}
bool Flag::operator*() const { return bool(*this); }
Flag::operator bool() const { return data_; }
bool Flag::operator!() const { return !bool(*this); }
bool Flag::IsPresent() const { return (bool)*pOption_; }
} // namespace pmon::lin::util::cli

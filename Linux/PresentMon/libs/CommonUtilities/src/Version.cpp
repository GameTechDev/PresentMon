// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/Version.h>

#include <string>

namespace pmon::lin::util {
namespace {
[[nodiscard]] std::string FormatPrereleaseLine()
{
	if (kPresentMonVersionPrerelease[0] == '\0') {
		return "prerelease: -";
	}
	return std::string{"prerelease: "} + kPresentMonVersionPrerelease;
}
} // namespace

const char* FormatVersionOutput()
{
	static const std::string formatted = [] {
		std::string out;
		out += "presentmon ";
		out += kPresentMonVersionFull;
		out += "\nversion: ";
		out += kPresentMonVersionFull;
		out += "\nbase: ";
		out += kPresentMonVersionBase;
		out += '\n';
		out += FormatPrereleaseLine();
		out += "\ncommit: ";
		out += kPresentMonGitSha;
		out += "\ncommit-dirty: ";
		out += kPresentMonGitDirty;
		out += "\nbuilt: ";
		out += kPresentMonBuildTimestampUtc;
		out += "\ncompiler: ";
		out += kPresentMonCompilerId;
		out += "\nbuild-type: ";
		out += kPresentMonBuildType;
		out += "\ntarget: ";
		out += kPresentMonTargetTriplet;
		out += '\n';
		return out;
	}();
	return formatted.c_str();
}
} // namespace pmon::lin::util

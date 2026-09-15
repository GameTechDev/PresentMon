// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/sys/ProcessGroups.h>

#include <cstddef>
#include <grp.h>
#include <string>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <vector>

namespace pmon::lin::util {
bool ProcessHasUnixGroup(const std::string& groupName)
{
	group gr{};
	group* grResult = nullptr;
	std::array<char, 4096> buffer{};
	if (getgrnam_r(groupName.c_str(), &gr, buffer.data(), buffer.size(), &grResult) != 0 || grResult == nullptr) {
		return false;
	}
	const gid_t target = gr.gr_gid;
	if (getegid() == target) {
		return true;
	}
	const int count = getgroups(0, nullptr);
	if (count <= 0) {
		return false;
	}
	std::vector<gid_t> groups(static_cast<std::size_t>(count));
	if (getgroups(count, groups.data()) < 0) {
		return false;
	}
	for (const gid_t gid : groups) {
		if (gid == target) {
			return true;
		}
	}
	return false;
}
} // namespace pmon::lin::util

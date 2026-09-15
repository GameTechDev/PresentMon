// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "WorkloadAutokill.h"

#include <signal.h>
#include <spdlog/spdlog.h>

#include <cerrno>
#include <cstring>

#include <csignal>

namespace pmon::lin::ses {
void AutokillPresentWorkload(int workloadPid, int directChildPid)
{
	if (workloadPid <= 0) {
		return;
	}
	if (kill(workloadPid, 0) != 0) {
		spdlog::debug("autokill: workload pid={} not running (direct child pid={})", workloadPid, directChildPid);
		return;
	}
	spdlog::info("autokill: SIGTERM workload pid={} (direct child pid={})", workloadPid, directChildPid);
	if (kill(workloadPid, SIGTERM) != 0) {
		spdlog::warn("autokill: SIGTERM failed for workload pid={}: {}", workloadPid, std::strerror(errno));
	}
}
} // namespace pmon::lin::ses

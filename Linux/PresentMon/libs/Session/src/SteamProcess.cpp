// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SteamProcess.h"

#include <dirent.h>
#include <spdlog/spdlog.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace chro = std::chrono;

namespace pmon::lin::ses {
namespace {
[[nodiscard]] bool IsSameUidAsSelf(const pid_t pid)
{
	std::ifstream status("/proc/" + std::to_string(pid) + "/status");
	if (!status) {
		return false;
	}
	std::string line;
	while (std::getline(status, line)) {
		if (!line.starts_with("Uid:")) {
			continue;
		}
		const auto tab = line.find('\t');
		if (tab == std::string::npos) {
			return false;
		}
		const long procUid = std::strtol(line.c_str() + tab + 1, nullptr, 10);
		return procUid == static_cast<long>(getuid());
	}
	return false;
}

[[nodiscard]] std::optional<std::string> ReadProcExePath(const pid_t pid)
{
	std::string linkPath = "/proc/" + std::to_string(pid) + "/exe";
	std::array<char, 512> buffer{};
	const ssize_t len = readlink(linkPath.c_str(), buffer.data(), buffer.size() - 1);
	if (len < 0) {
		return std::nullopt;
	}
	buffer[static_cast<std::size_t>(len)] = '\0';
	return std::string(buffer.data());
}

[[nodiscard]] std::vector<pid_t> ListSteamClientPids()
{
	std::vector<pid_t> pids;
	DIR* dir = opendir("/proc");
	if (dir == nullptr) {
		return pids;
	}
	const dirent* entry = nullptr;
	while ((entry = readdir(dir)) != nullptr) {
		if (entry->d_name[0] < '0' || entry->d_name[0] > '9') {
			continue;
		}
		const pid_t pid = static_cast<pid_t>(std::strtol(entry->d_name, nullptr, 10));
		if (pid <= 0 || !IsSameUidAsSelf(pid)) {
			continue;
		}
		const auto exe = ReadProcExePath(pid);
		if (exe && IsSteamClientExePath(*exe)) {
			pids.push_back(pid);
		}
	}
	closedir(dir);
	return pids;
}

void RequestSteamClientShutdown()
{
	const std::string steamExe = FindSteamExecutable();
	if (steamExe.empty()) {
		spdlog::warn("SteamProcess: cannot request shutdown — steam not on PATH");
		return;
	}
	const pid_t pid = fork();
	if (pid < 0) {
		spdlog::warn("SteamProcess: fork for steam -shutdown failed: {}", std::strerror(errno));
		return;
	}
	if (pid == 0) {
		// Start the child with every signal deliverable; the parent's blocked signals are inherited across exec.
		sigset_t noSignals{};
		(void)sigemptyset(&noSignals);
		(void)sigprocmask(SIG_SETMASK, &noSignals, nullptr);
		execl(steamExe.c_str(), steamExe.c_str(), "-shutdown", static_cast<char*>(nullptr));
		_exit(127);
	}
	int status = 0;
	(void)waitpid(pid, &status, 0);
}

void TerminateSteamClientProcesses()
{
	for (const pid_t pid : ListSteamClientPids()) {
		spdlog::info("SteamProcess: SIGTERM steam client pid={}", pid);
		kill(pid, SIGTERM);
	}
}
} // namespace

bool IsSteamClientExePath(const std::string& exePath)
{
	if (exePath.empty()) {
		return false;
	}
	return fs::path(exePath).filename() == "steam";
}

bool IsSteamClientRunning() { return !ListSteamClientPids().empty(); }

std::string FindSteamExecutable()
{
	const char* pathEnv = std::getenv("PATH");
	if (pathEnv == nullptr) {
		return {};
	}
	std::string pathList(pathEnv);
	std::size_t start = 0;
	while (start <= pathList.size()) {
		const std::size_t colon = pathList.find(':', start);
		const std::string dir = pathList.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
		if (!dir.empty()) {
			const fs::path candidate = fs::path(dir) / "steam";
			std::error_code ec;
			if (fs::is_regular_file(candidate, ec) && access(candidate.c_str(), X_OK) == 0) {
				return fs::weakly_canonical(candidate, ec).string();
			}
		}
		if (colon == std::string::npos) {
			break;
		}
		start = colon + 1;
	}
	return {};
}

void EnsureSteamClientStopped(const chro::milliseconds grace)
{
	if (!IsSteamClientRunning()) {
		return;
	}
	spdlog::info("SteamProcess: steam client still running; requesting shutdown");
	RequestSteamClientShutdown();
	const auto deadline = chro::steady_clock::now() + grace;
	while (IsSteamClientRunning() && chro::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(chro::milliseconds{200});
	}
	if (!IsSteamClientRunning()) {
		return;
	}
	spdlog::warn("SteamProcess: steam client still running after -shutdown; sending SIGTERM");
	TerminateSteamClientProcesses();
	std::this_thread::sleep_for(chro::seconds{2});
	if (IsSteamClientRunning()) {
		spdlog::warn("SteamProcess: steam client still running after SIGTERM");
	}
}
} // namespace pmon::lin::ses

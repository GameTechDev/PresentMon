// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureInternal.h"

#include <Session/SessionRun.h>

#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

extern char** environ;

namespace fs = std::filesystem;

namespace pmon::lin::ses {
namespace {
[[nodiscard]] std::optional<std::string> ReadSelfExePath()
{
	std::string path(512, '\0');
	while (true) {
		const ssize_t len = readlink("/proc/self/exe", path.data(), path.size());
		if (len < 0) {
			return std::nullopt;
		}
		if (static_cast<std::size_t>(len) < path.size()) {
			path.resize(static_cast<std::size_t>(len));
			return path;
		}
		path.resize(path.size() * 2);
	}
}

[[nodiscard]] std::vector<char*> BuildArgv(std::span<const std::string> childArgv)
{
	std::vector<char*> argv;
	argv.reserve(childArgv.size() + 1);
	for (const auto& arg : childArgv) {
		argv.push_back(const_cast<char*>(arg.c_str()));
	}
	argv.push_back(nullptr);
	return argv;
}

[[nodiscard]] std::vector<std::string> BuildEnvironBlock(const std::vector<std::string>& extra)
{
	const auto environmentKey = [](const std::string_view entry) -> std::string_view {
		const std::size_t delimiter = entry.find('=');
		return delimiter == std::string_view::npos ? entry : entry.substr(0, delimiter);
	};

	std::unordered_map<std::string_view, std::size_t> extraByKey;
	for (std::size_t index = 0; index < extra.size(); ++index) {
		extraByKey[environmentKey(extra[index])] = index;
	}

	std::vector<std::string> block;
	for (char** env = environ; env != nullptr && *env != nullptr; ++env) {
		if (!extraByKey.contains(environmentKey(*env))) {
			block.emplace_back(*env);
		}
	}
	for (std::size_t index = 0; index < extra.size(); ++index) {
		if (extraByKey.at(environmentKey(extra[index])) == index) {
			block.push_back(extra[index]);
		}
	}
	return block;
}

[[nodiscard]] std::vector<char*> EnvironPointers(std::vector<std::string>& block)
{
	std::vector<char*> ptrs;
	ptrs.reserve(block.size() + 1);
	for (auto& s : block) {
		ptrs.push_back(s.data());
	}
	ptrs.push_back(nullptr);
	return ptrs;
}

[[nodiscard]] std::string ResolveChildExecutablePath(const std::string& argv0)
{
	if (argv0.empty()) {
		return {};
	}
	if (argv0.find('/') != std::string::npos) {
		return argv0;
	}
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
			const fs::path candidate = fs::path(dir) / argv0;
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
} // namespace

namespace cap {
[[nodiscard]] pid_t ForkExecSupervisorProcess(std::span<const std::string> argv,
											  std::optional<std::string> workingDirectory,
											  const std::vector<std::string>& extraEnv)
{
	std::vector<std::string> execArgv(argv.begin(), argv.end());
	if (!execArgv.empty()) {
		const std::string resolvedExe = ResolveChildExecutablePath(execArgv.front());
		if (!resolvedExe.empty()) {
			execArgv.front() = resolvedExe;
		}
	}
	const pid_t pid = fork();
	if (pid < 0) {
		return -1;
	}
	if (pid == 0) {
		if (workingDirectory) {
			if (chdir(workingDirectory->c_str()) != 0) {
				_exit(127);
			}
		}
		// The signal mask is inherited across exec; the parent blocks SIGHUP/SIGUSR1 for its own signalfd handling,
		// and the workload must start with every signal deliverable.
		sigset_t noSignals{};
		(void)sigemptyset(&noSignals);
		(void)sigprocmask(SIG_SETMASK, &noSignals, nullptr);
		auto envBlock = BuildEnvironBlock(extraEnv);
		auto envPtrs = EnvironPointers(envBlock);
		auto argvPtrs = BuildArgv(execArgv);
		execve(argvPtrs[0], argvPtrs.data(), envPtrs.data());
		_exit(127);
	}
	return pid;
}
} // namespace cap

std::string ResolveExecutableDirectory()
{
	const auto exe = ReadSelfExePath();
	if (!exe) {
		return {};
	}
	const fs::path dir = fs::path(*exe).parent_path();
	return dir.string();
}

std::string ResolveAbsoluteDirectory(const std::string& path)
{
	if (path.empty()) {
		return {};
	}
	std::error_code ec;
	const fs::path absolute = fs::absolute(path, ec);
	if (ec) {
		return path;
	}
	const fs::path canonical = fs::weakly_canonical(absolute, ec);
	if (!ec) {
		return canonical.string();
	}
	return absolute.string();
}
} // namespace pmon::lin::ses

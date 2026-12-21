// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/ControlServer.h>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <optional>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace pmon::lin::pb2 {
namespace {
struct ParsedCommand
{
	std::string name;
	std::string arg;
};

[[nodiscard]] ParsedCommand ParseCommand(std::string cmd)
{
	while (!cmd.empty() && (cmd.back() == '\r' || cmd.back() == '\n' || cmd.back() == ' ')) {
		cmd.pop_back();
	}
	if (!cmd.empty() && cmd.front() == '%') {
		cmd.erase(cmd.begin());
	}
	const auto sp = cmd.find(' ');
	if (sp == std::string::npos) {
		return {std::move(cmd), {}};
	}
	return {cmd.substr(0, sp), cmd.substr(sp + 1)};
}

/// Parses an optional unsigned integer field from the flat control JSON payload.
/// Throws when a present field is malformed or outside the uint32_t range.
[[nodiscard]] std::optional<uint32_t> ParseUint32Field_(const std::string& arg, const std::string& fieldName,
														bool requireNonzero)
{
	const std::string fieldToken = "\"" + fieldName + "\"";
	const auto fieldPos = arg.find(fieldToken);
	if (fieldPos == std::string::npos) {
		return std::nullopt;
	}

	size_t cursor = fieldPos + fieldToken.size();
	while (cursor < arg.size() && std::isspace((unsigned char)arg[cursor])) {
		++cursor;
	}
	if (cursor >= arg.size() || arg[cursor] != ':') {
		throw std::invalid_argument("invalid " + fieldName + ": missing ':'");
	}
	++cursor;
	while (cursor < arg.size() && std::isspace((unsigned char)arg[cursor])) {
		++cursor;
	}

	uint32_t value = 0;
	const char* const pBegin = arg.data() + cursor;
	const char* const pEnd = arg.data() + arg.size();
	const auto conversion = std::from_chars(pBegin, pEnd, value, 10);
	if (conversion.ec != std::errc{} || conversion.ptr == pBegin) {
		throw std::invalid_argument("invalid " + fieldName + ": expected uint32");
	}

	const char* pTail = conversion.ptr;
	while (pTail != pEnd && std::isspace((unsigned char)*pTail)) {
		++pTail;
	}
	if (pTail != pEnd && *pTail != ',' && *pTail != '}') {
		throw std::invalid_argument("invalid " + fieldName + ": trailing characters");
	}
	if (requireNonzero && value == 0) {
		throw std::invalid_argument("invalid " + fieldName + ": value must be nonzero");
	}
	return value;
}
} // namespace

WaitForFrameRequest ParseWaitForFrameRequest(const std::string& arg)
{
	WaitForFrameRequest request;
	if (const auto appFrameId = ParseUint32Field_(arg, "appFrameId", true)) {
		request.appFrameId = *appFrameId;
	}
	if (const auto timeoutMs = ParseUint32Field_(arg, "timeoutMs", false)) {
		request.timeoutMs = *timeoutMs;
	}
	request.timeoutMs = std::min(request.timeoutMs, 5000u);
	return request;
}

ControlServer::~ControlServer() { Stop(); }

void ControlServer::SetHandlers(std::map<std::string, ControlHandler> handlers) { handlers_ = std::move(handlers); }

void ControlServer::SetDisconnectHandler(std::function<void()> handler) { disconnectHandler_ = std::move(handler); }

std::string ControlServer::FormatResponse(const std::string& payload) { return std::string("%%{") + payload + "}%%\n"; }

void ControlServer::StartStdio()
{
	stop_ = false;
	std::array<int, 2> fds = {-1, -1};
	if (pipe2(fds.data(), O_NONBLOCK | O_CLOEXEC) != 0) {
		throw std::runtime_error("ControlServer pipe2() failed");
	}
	wakeReadFd_ = fds[0];
	wakeWriteFd_ = fds[1];
	try {
		stdioThread_ = std::thread([this] { StdioThread_(); });
	} catch (...) {
		::close(wakeReadFd_);
		::close(wakeWriteFd_);
		wakeReadFd_ = -1;
		wakeWriteFd_ = -1;
		throw;
	}
}

void ControlServer::Stop()
{
	stop_ = true;
	if (wakeWriteFd_ >= 0) {
		const char byte = 1;
		if (::write(wakeWriteFd_, &byte, 1) < 0 && errno != EAGAIN) {
			spdlog::warn("ControlServer failed to signal its worker: errno={}", errno);
		}
	}
	if (stdioThread_.joinable()) {
		stdioThread_.join();
	}
	if (wakeReadFd_ >= 0) {
		::close(wakeReadFd_);
		wakeReadFd_ = -1;
	}
	if (wakeWriteFd_ >= 0) {
		::close(wakeWriteFd_);
		wakeWriteFd_ = -1;
	}
}

std::string ControlServer::HandleCommand(const std::string& commandLine)
{
	const auto command = ParseCommand(commandLine);
	try {
		const auto it = handlers_.find(command.name);
		if (it == handlers_.end()) {
			return std::string("error: unknown command ") + command.name;
		}
		return it->second(command.arg);
	} catch (const std::exception& ex) {
		return std::string("error: ") + ex.what();
	}
}

void ControlServer::StdioThread_()
{
	std::string pending;
	std::vector<char> buf(1024);
	while (!stop_) {
		std::array<pollfd, 2> pfds{};
		pfds[0].fd = STDIN_FILENO;
		pfds[0].events = POLLIN;
		pfds[1].fd = wakeReadFd_;
		pfds[1].events = POLLIN;
		const int pr = ::poll(pfds.data(), pfds.size(), 200);
		if (pr < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (stop_) {
			break;
		}
		if (pfds[1].revents & POLLIN) {
			std::array<char, 16> discard{};
			while (::read(wakeReadFd_, discard.data(), discard.size()) > 0) {
			}
			if (stop_) {
				break;
			}
		}
		if (!(pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
			continue;
		}
		const ssize_t n = ::read(STDIN_FILENO, buf.data(), buf.size());
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (n == 0) {
			break;
		}
		pending.append(buf.data(), (size_t)n);
		for (;;) {
			const auto nl = pending.find('\n');
			if (nl == std::string::npos) {
				break;
			}
			std::string line = pending.substr(0, nl);
			pending.erase(0, nl + 1);
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (line.empty()) {
				continue;
			}
			const std::string response = FormatResponse(HandleCommand(line));
			if (std::fwrite(response.data(), 1, response.size(), stdout) != response.size() ||
				std::fflush(stdout) != 0) {
				break;
			}
		}
	}
	// Leaving the loop without a stop request means the control pipe ended or failed.
	if (!stop_ && disconnectHandler_) {
		disconnectHandler_();
	}
}
} // namespace pmon::lin::pb2

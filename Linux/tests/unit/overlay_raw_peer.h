// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayProto.h>

#include <Ipc/PacketCodec.h>
#include <Ipc/Wire.h>

#include "unit_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

/// Shared helpers of the overlay channel tests (raw peer that plays a injected framework connection).
namespace overlay_test {
namespace ipc = pmon::lin::ipc;
namespace ovl = pmon::lin::ovl;
namespace chro = std::chrono;

using unit_test::WaitFor;

/// Overlay records one raw peer received.
struct ReceivedOverlay
{
	std::vector<ovl::OverlayControl> controls;
	std::vector<ovl::SeriesSchema> schemas;
	std::vector<ovl::SeriesPoints> points;
	std::vector<ovl::SeriesClear> clears;
};

/// Raw Overlay channel peer whose connection belongs to a distinct process: a short-lived child performs the
/// connect on the shared fd, so SO_PEERCRED (the pid the recorder routes by) names that child while this test process
/// keeps using the socket. One test process plays several runtimes this way.
class RawOverlayPeer
{
public:
	explicit RawOverlayPeer(const std::string& spec)
	{
		fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
		REQUIRE(fd_ >= 0);
		sockaddr_un addr{};
		addr.sun_family = AF_UNIX;
		const std::string name = spec.substr(1);
		std::memcpy(addr.sun_path + 1, name.data(), name.size());
		const auto length = (socklen_t)(offsetof(sockaddr_un, sun_path) + 1 + name.size());
		const pid_t child = fork();
		REQUIRE(child >= 0);
		if (child == 0) {
			_exit(connect(fd_, reinterpret_cast<const sockaddr*>(&addr), length) == 0 ? 0 : 1);
		}
		int status = 0;
		REQUIRE(waitpid(child, &status, 0) == child);
		REQUIRE((WIFEXITED(status) && WEXITSTATUS(status) == 0));
		pid_ = (uint32_t)child;
		const ipc::Hello hello{.channel = ipc::ChannelKind::Overlay,
							   .api = ipc::GraphicsApi::Vulkan,
							   .pid = pid_,
							   .forkGeneration = 0,
							   .frameworkInstanceId = pid_,
							   .build = ipc::LocalBuildIdentity()};
		const std::vector<std::byte> bytes =
			ipc::EncodePacketToVector(ipc::PacketHeader{.channel = ipc::ChannelKind::Connection,
														.messageType = (uint16_t)ipc::TransportMessage::Hello,
														.sequence = 0},
									  hello);
		REQUIRE(send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL) == (ssize_t)bytes.size());
	}
	/// Pid the recorder sees for this peer.
	[[nodiscard]] uint32_t Pid() const { return pid_; }
	~RawOverlayPeer() { Close(); }
	RawOverlayPeer(const RawOverlayPeer&) = delete;
	RawOverlayPeer& operator=(const RawOverlayPeer&) = delete;

	void Close()
	{
		if (fd_ >= 0) {
			close(fd_);
			fd_ = -1;
		}
	}

	/// Overlay records queued now (Welcome and other transport records are skipped).
	[[nodiscard]] ReceivedOverlay Drain() const
	{
		ReceivedOverlay received;
		std::vector<std::byte> bytes(ipc::MaxDatagramBytes(ipc::ChannelKind::Overlay));
		while (true) {
			const ssize_t n = recv(fd_, bytes.data(), bytes.size(), MSG_DONTWAIT);
			if (n <= 0) {
				return received;
			}
			ipc::PacketReader reader(std::span<const std::byte>(bytes.data(), (std::size_t)n));
			const ipc::PacketHeader header = reader.Read<ipc::PacketHeader>();
			if (header.channel != ipc::ChannelKind::Overlay) {
				continue;
			}
			if (header.messageType == ovl::kOverlayControl) {
				received.controls.push_back(reader.Read<ovl::OverlayControl>());
			} else if (header.messageType == ovl::kOverlaySeriesSchema) {
				received.schemas.push_back(reader.Read<ovl::SeriesSchema>());
			} else if (header.messageType == ovl::kOverlaySeriesPoints) {
				received.points.push_back(reader.Read<ovl::SeriesPoints>());
			} else if (header.messageType == ovl::kOverlaySeriesClear) {
				received.clears.push_back(reader.Read<ovl::SeriesClear>());
			}
		}
	}

	/// Waits for a Control record and returns the newest one.
	[[nodiscard]] ovl::OverlayControl WaitForControl() const
	{
		std::optional<ovl::OverlayControl> control;
		REQUIRE(WaitFor([&] {
			const ReceivedOverlay received = Drain();
			if (!received.controls.empty()) {
				control = received.controls.back();
			}
			return control.has_value();
		}));
		return *control;
	}
private:
	int fd_ = -1;
	uint32_t pid_ = 0;
};
} // namespace overlay_test

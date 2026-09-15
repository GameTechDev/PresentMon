// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerHost/VulkanCaptureIpc.h>

namespace pmon::lin::vkp {
/// Layer-process client for sending IPC records to the capture host.
class ILayerIpcClient
{
public:
	virtual ~ILayerIpcClient() = default;
	virtual bool Send(const pmon::lin::vkp::VulkanCaptureIpcMessage& message) = 0;
};

/// In-process layer hook implementation (`PresentLayer.cpp` entrypoints).
class ILayerPayload
{
public:
	virtual ~ILayerPayload() = default;
};
} // namespace pmon::lin::vkp

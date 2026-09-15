// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "LayerLog.h"

#include <CommonUtilities/log/IsolatedEnvLogger.h>
#include <CommonUtilities/log/LogFormat.h>
#include "CommonUtilities/log/LogLevel.h"
#include <string>
#include <VulkanLayerHost/VulkanCaptureIpc.h>

namespace pmon::lin::vlay {
using namespace util;
namespace vk = pmon::lin::vkp;

namespace {
/// Process-wide layer logger writing to the env-specified isolated log destination.
log::IsolatedEnvLogger gLayerLogger({
	.registryName = "VLAY",
	.destEnvVar = vk::kPmonLayerLogEnv,
	.levelEnvVar = vk::kPmonLayerLogLevelEnv,
	.spdlogPattern = log::kSpdlogVlayPatternPmvl,
	.spdlogPatternPlain = log::kSpdlogVlayPatternPmvlPlain,
	.formatLineTag = log::kPmvlTag,
});
} // namespace

void WriteFormattedLine(const log::Level level, const std::string& message) { gLayerLogger.Write(level, message); }
} // namespace pmon::lin::vlay

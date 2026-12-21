// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanHelpers.h"

namespace pmon::lin::ovl::vk {
DeviceDispatch LoadOverlayDispatch(const vlay::DeviceContext& device)
{
	DeviceDispatch dispatch = vlay::LoadDeviceDispatch(device);
#define PMON_OVL_REQUIRE(name) vlay::RequireDeviceFunction(dispatch.name, #name);
	PMON_OVL_DEVICE_FUNCTIONS(PMON_OVL_REQUIRE)
#undef PMON_OVL_REQUIRE
	return dispatch;
}
} // namespace pmon::lin::ovl::vk

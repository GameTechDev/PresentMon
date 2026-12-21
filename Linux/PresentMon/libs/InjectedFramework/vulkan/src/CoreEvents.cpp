// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CoreEvents.h"

#include <InjectedFramework/Log.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <cstdint>
#include <format>

namespace pmon::lin::vlay {
using namespace util;

void LogEditRecords(const std::span<const EditRecord> records, const char* hook)
{
	for (const EditRecord& record : records) {
		diag::LogFields fields;
		fields.Add("adapter", record.requester)
			.Add("hook", hook)
			.Add("kind", record.kind)
			.Add("value", record.value)
			.Add("status", EditStatusToken(record.status));
		if (record.status == EditStatus::Conflict) {
			fields.Add("reason", record.reason);
			ifr::LogEvent(log::Level::Warn, diag::kEditConflict, fields, "{} edit refused: {} {} ({})",
						  record.requester, record.kind, record.value, record.reason);
		} else {
			ifr::LogEvent(log::Level::Debug, diag::kEditApplied, fields, "{} edit {}: {} {}", record.requester,
						  EditStatusToken(record.status), record.kind, record.value);
		}
	}
}

void LogSurfaceDestroyed(const RetiredSwapchain& retired, const bool leaked)
{
	const auto handle = reinterpret_cast<uint64_t>(retired.swapchain);
	ifr::LogEvent(leaked ? log::Level::Warn : log::Level::Info, diag::kSurfaceDestroyed,
				  diag::LogFields{}
					  .Add("surface_id", retired.surfaceId)
					  .Add("presents", retired.presents)
					  .Add("handle", std::format("0x{:x}", handle))
					  .Add("leaked", leaked),
				  "swapchain 0x{:x} (surface {}) destroyed after {} present(s){}", handle, retired.surfaceId,
				  retired.presents, leaked ? "; the application leaked it past vkDestroyDevice" : "");
}
} // namespace pmon::lin::vlay

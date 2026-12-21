// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/RecordDeclaration.h>

#include <utility>
#include <vector>

namespace pmon::lin::ipc {
namespace {
/// Every registration as (channel, declaration), in registration order. A function-local static so registrations
/// made by other translation units' static initializers are safe.
std::vector<std::pair<ChannelKind, RecordDeclarationFn>>& Registrations_()
{
	static std::vector<std::pair<ChannelKind, RecordDeclarationFn>> registrations;
	return registrations;
}
} // namespace

void AddRecordDeclaration(const ChannelKind channel, RecordDeclarationFn declare)
{
	Registrations_().emplace_back(channel, std::move(declare));
}

void DeclareRecords(const ChannelKind channel, RawEventDispatcher& dispatcher)
{
	for (const auto& [registered, declare] : Registrations_()) {
		if (registered == channel) {
			declare(dispatcher);
		}
	}
}
} // namespace pmon::lin::ipc

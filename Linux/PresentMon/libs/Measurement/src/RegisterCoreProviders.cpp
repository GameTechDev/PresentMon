// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PollScheduler.h"
#include "ProviderFactoryRegistry.h"
#include "StreamCoordinatorImpl.h"
#include "StreamRegistry.h"
#include "IStreamProvider.h"

#include <memory>
#include <vector>

namespace pmon::lin::msr {
std::vector<std::unique_ptr<IStreamProvider>> CreateCoreStreamProviders(PollScheduler& pollScheduler,
																		StreamRegistry& registry,
																		StreamCoordinatorImpl& coordinator)
{
	std::vector<std::unique_ptr<IStreamProvider>> providers;
	for (const ProviderFactoryRegistration& entry : ProviderFactoryRegistry::Instance().SortedRegistrations()) {
		if (entry.kind == ProviderRegistrationKind::Primary && entry.primaryFactory) {
			providers.push_back(entry.primaryFactory(pollScheduler));
		}
	}
	for (const ProviderFactoryRegistration& entry : ProviderFactoryRegistry::Instance().SortedRegistrations()) {
		if (entry.kind == ProviderRegistrationKind::Derived && entry.derivedFactory) {
			providers.push_back(entry.derivedFactory(pollScheduler, registry, coordinator));
		}
	}
	return providers;
}
} // namespace pmon::lin::msr

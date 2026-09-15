// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "ProviderFactoryRegistry.h"

#include <algorithm>

namespace pmon::lin::msr {
ProviderFactoryRegistry& ProviderFactoryRegistry::Instance()
{
	static ProviderFactoryRegistry registry;
	return registry;
}

void ProviderFactoryRegistry::Register(ProviderFactoryRegistration registration)
{
	registrations_.push_back(std::move(registration));
}

std::vector<ProviderFactoryRegistration> ProviderFactoryRegistry::SortedRegistrations() const
{
	std::vector<ProviderFactoryRegistration> sorted = registrations_;
	std::ranges::sort(sorted, [](const ProviderFactoryRegistration& a, const ProviderFactoryRegistration& b) {
		if (a.priority != b.priority) {
			return a.priority > b.priority;
		}
		return static_cast<int>(a.kind) < static_cast<int>(b.kind);
	});
	return sorted;
}

void RegisterPrimaryStreamProvider(const int priority, PrimaryStreamProviderFactory factory)
{
	ProviderFactoryRegistry::Instance().Register(ProviderFactoryRegistration{.kind = ProviderRegistrationKind::Primary,
																			 .priority = priority,
																			 .primaryFactory = std::move(factory),
																			 .derivedFactory = {}});
}

void RegisterDerivedStreamProvider(const int priority, DerivedStreamProviderFactory factory)
{
	ProviderFactoryRegistry::Instance().Register(ProviderFactoryRegistration{.kind = ProviderRegistrationKind::Derived,
																			 .priority = priority,
																			 .primaryFactory = {},
																			 .derivedFactory = std::move(factory)});
}
} // namespace pmon::lin::msr

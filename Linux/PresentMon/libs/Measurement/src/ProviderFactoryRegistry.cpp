// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "ProviderFactoryRegistry.h"

#include <Measurement/InjectedModuleRequirements.h>

#include <algorithm>
#include <utility>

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

std::vector<std::string> RequiredInjectedModules()
{
	std::vector<std::string> modules;
	for (const ProviderFactoryRegistration& registration : ProviderFactoryRegistry::Instance().SortedRegistrations()) {
		for (const std::string& module : registration.injectedModules) {
			if (std::ranges::find(modules, module) == modules.end()) {
				modules.push_back(module);
			}
		}
	}
	return modules;
}

void RegisterPrimaryStreamProvider(const int priority, PrimaryStreamProviderFactory factory,
								   std::vector<std::string> injectedModules)
{
	ProviderFactoryRegistry::Instance().Register(
		ProviderFactoryRegistration{.kind = ProviderRegistrationKind::Primary,
									.priority = priority,
									.primaryFactory = std::move(factory),
									.derivedFactory = {},
									.injectedModules = std::move(injectedModules)});
}

void RegisterDerivedStreamProvider(const int priority, DerivedStreamProviderFactory factory)
{
	ProviderFactoryRegistry::Instance().Register(ProviderFactoryRegistration{.kind = ProviderRegistrationKind::Derived,
																			 .priority = priority,
																			 .primaryFactory = {},
																			 .derivedFactory = std::move(factory),
																			 .injectedModules = {}});
}
} // namespace pmon::lin::msr

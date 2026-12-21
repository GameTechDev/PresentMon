// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include "PollScheduler.h"
#include "StreamCoordinatorImpl.h"
#include "StreamRegistry.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pmon::lin::msr {
enum class ProviderRegistrationKind
{
	Primary,
	Derived,
};

using PrimaryStreamProviderFactory = std::function<std::unique_ptr<IStreamProvider>(PollScheduler& pollScheduler)>;
using DerivedStreamProviderFactory = std::function<std::unique_ptr<IStreamProvider>(
	PollScheduler& pollScheduler, StreamRegistry& registry, StreamCoordinatorImpl& coordinator)>;

struct ProviderFactoryRegistration
{
	/// Primary or derived provider.
	ProviderRegistrationKind kind = ProviderRegistrationKind::Primary;
	/// Higher runs first in the sorted registration order.
	int priority = 0;
	/// Factory for a primary provider (null for a derived one).
	PrimaryStreamProviderFactory primaryFactory;
	/// Factory for a derived provider (null for a primary one).
	DerivedStreamProviderFactory derivedFactory;
	/// Injected framework modules (PMON_MODULES tokens) the provider needs in the child; empty when it needs none.
	std::vector<std::string> injectedModules{};
};

class ProviderFactoryRegistry
{
public:
	[[nodiscard]] static ProviderFactoryRegistry& Instance();

	void Register(ProviderFactoryRegistration registration);
	[[nodiscard]] std::vector<ProviderFactoryRegistration> SortedRegistrations() const;
private:
	std::vector<ProviderFactoryRegistration> registrations_;
};

/// Registers a primary provider; `injectedModules` are the PMON_MODULES tokens it needs (see RequiredInjectedModules).
void RegisterPrimaryStreamProvider(int priority, PrimaryStreamProviderFactory factory,
								   std::vector<std::string> injectedModules = {});
void RegisterDerivedStreamProvider(int priority, DerivedStreamProviderFactory factory);
} // namespace pmon::lin::msr

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include "PollScheduler.h"
#include "StreamCoordinatorImpl.h"
#include "StreamRegistry.h"

#include <functional>
#include <memory>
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
	ProviderRegistrationKind kind = ProviderRegistrationKind::Primary;
	int priority = 0;
	PrimaryStreamProviderFactory primaryFactory;
	DerivedStreamProviderFactory derivedFactory;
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

void RegisterPrimaryStreamProvider(int priority, PrimaryStreamProviderFactory factory);
void RegisterDerivedStreamProvider(int priority, DerivedStreamProviderFactory factory);
} // namespace pmon::lin::msr

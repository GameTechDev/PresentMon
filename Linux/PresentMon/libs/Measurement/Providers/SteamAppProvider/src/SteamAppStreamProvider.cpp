// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IStreamProvider.h"
#include "Measurement/StreamEvent.h"
#include "SteamAppResolve.h"
#include <Measurement/StreamCatalog.h>
#include "StreamPollPresets.h"
#include "StreamProviderBase.h"
#include "StreamFormatPresets.h"
#include "ProviderFactoryRegistry.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace pmon::lin::msr::steam_app {
namespace {
class SteamAppStreamProvider final : public StreamProviderBase
{
public:
	SteamAppStreamProvider() = default;

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "pmon_steam_app"; }

	[[nodiscard]] std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid workloadPid) override
	{
		const bool procRootOk = access("/proc", R_OK) == 0;
		const SteamAppIdentity identity =
			workloadPid && workloadPid.value > 0 ? ResolveSteamAppIdentity(workloadPid.value) : SteamAppIdentity{};
		const bool idAvailable = procRootOk && identity.appId.has_value();
		const bool nameAvailable = procRootOk && !identity.appName.empty();
		ProviderDeviceCatalog workload{};
		workload.fingerprint = std::nullopt;
		workload.streams = {
			{.catalogId = "#steam_app_id",
			 .csvColumnName = "SteamAppId",
			 .exportOrdinal = 400,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::WorkloadPid,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = idAvailable,
			 .valueFormat = ::pmon::lin::pcom::fmt::kOpaqueIdInteger,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
			{.catalogId = "#steam_app_name",
			 .csvColumnName = "SteamAppName",
			 .exportOrdinal = 500,
			 .priority = 10,
			 .streamBinding = StreamBindingRequirement::WorkloadPid,
			 .delivery = StreamDelivery::Static,
			 .inputCatalogIds = {},
			 .available = nameAvailable,
			 .valueFormat = ::pmon::lin::pcom::fmt::kString,
			 .pollSchedule = ::pmon::lin::pcom::poll::kStatic},
		};
		return {workload};
	}

	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																 WorkloadPid workloadPid) override
	{
		if (!workloadPid || workloadPid.value <= 0) {
			return std::nullopt;
		}
		const SteamAppIdentity identity = ResolveSteamAppIdentity(workloadPid.value);
		if (binding.catalogId == "#steam_app_id") {
			if (!identity.appId) {
				return std::nullopt;
			}
			return *identity.appId;
		}
		if (binding.catalogId == "#steam_app_name") {
			if (identity.appName.empty()) {
				return std::nullopt;
			}
			return identity.appName;
		}
		return std::nullopt;
	}
};
} // namespace

namespace {
const bool kRegisterSteamAppProvider = [] {
	msr::RegisterPrimaryStreamProvider(10,
									   [](msr::PollScheduler&) { return std::make_unique<SteamAppStreamProvider>(); });
	return true;
}();
} // namespace
} // namespace pmon::lin::msr::steam_app

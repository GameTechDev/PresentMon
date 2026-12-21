// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionWorkload.h"
#include "MeasurementIpcTestHelpers.h"
#include "MeasurementBootstrap.h"
#include "SessionControlWaiter.h"

#include <Session/CaptureSessionConfig.h>
#include <Session/SessionRun.h>

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <unistd.h>

#include <optional>

namespace fs = std::filesystem;

namespace cap = pmon::lin::ses::cap;
namespace ses = pmon::lin::ses;

namespace {
[[nodiscard]] bool FrameExportHasCatalogId(const ses::CaptureSessionWorkload& workload, const char* catalogId)
{
	for (const ses::SessionLoadout::FrameExportColumn& column : workload.FrameExportColumns()) {
		if (column.leaf.catalogId == catalogId) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool FrameExportHasStreamIdForCatalogId(const ses::CaptureSessionWorkload& workload,
													  const char* catalogId)
{
	for (const ses::SessionLoadout::FrameExportColumn& column : workload.FrameExportColumns()) {
		if (column.leaf.catalogId == catalogId) {
			return column.leaf.streamId.has_value();
		}
	}
	return false;
}

void WritePortableSteamAppManifest_(const fs::path& homeRoot)
{
	const fs::path manifestPath = homeRoot / ".local/share/Steam/steamapps/appmanifest_730.acf";
	fs::create_directories(manifestPath.parent_path());
	std::ofstream manifest(manifestPath);
	REQUIRE(manifest);
	manifest << "\"AppState\"\n{\n\t\"appid\"\t\t\"730\"\n\t\"name\"\t\t\"Portable CI Stub\"\n}\n";
}

class ScopedHomeOverride
{
public:
	explicit ScopedHomeOverride(fs::path homeRoot)
		: homeRoot_(std::move(homeRoot))
		, priorHome_(std::getenv("HOME"))
	{
		setenv("HOME", homeRoot_.c_str(), 1);
	}

	~ScopedHomeOverride()
	{
		if (priorHome_ != nullptr) {
			setenv("HOME", priorHome_, 1);
		} else {
			unsetenv("HOME");
		}
	}

	ScopedHomeOverride(const ScopedHomeOverride&) = delete;
	ScopedHomeOverride& operator=(const ScopedHomeOverride&) = delete;
private:
	fs::path homeRoot_;
	const char* priorHome_;
};
} // namespace

// ResolveSteamAppIdentity reads /proc/pid/environ (exec-time environ only on Linux).
// ctest supplies SteamAppId via catch_discover_tests ENVIRONMENT.
TEST_CASE("OnPresenterLocked materializes Steam static exports before ApplyLoadoutSubscriptions",
		  "[unit][ci][session][steam]")
{
	const int workloadPid = static_cast<int>(getpid());

	const fs::path portableHome = fs::temp_directory_path() / "pmon_steam_lock_test_home";
	std::error_code removeEc;
	fs::remove_all(portableHome, removeEc);
	WritePortableSteamAppManifest_(portableHome);
	const ScopedHomeOverride portableHomeScope(portableHome);

	ses::SessionIpcListener listener(false);
	listener.Frame().Arbiter().SetPresentBasedLock(true);
	pmon::lin::test::ObservePresent(listener.Frame(), workloadPid, 0.0);
	REQUIRE(listener.Frame().LockedPresenterPid().has_value());
	REQUIRE(*listener.Frame().LockedPresenterPid() == workloadPid);

	ses::MeasurementBootstrap bootstrap;
	const ses::SessionLoadout plan = bootstrap.BuildDefaultLoadout(true, false);
	ses::CaptureSessionConfig config{};
	config.runOptions.supervisorLayout = ses::SessionSupervisorLayout::Supervisor;

	cap::SessionControlWaiter control;
	ses::CaptureSessionWorkload workload(listener, plan, config, control);
	workload.OnPresenterLocked();

	const std::optional<pmon::lin::msr::StreamPayload> appId =
		workload.QueryStaticStream("#steam_app_id", std::nullopt);
	REQUIRE(appId.has_value());
	REQUIRE(FrameExportHasCatalogId(workload, "#steam_app_id"));
	REQUIRE(FrameExportHasCatalogId(workload, "#steam_app_name"));

	fs::remove_all(portableHome, removeEc);
}

TEST_CASE("OnPresenterLocked assigns stream ids for all-columns Steam exports", "[unit][ci][session][steam]")
{
	const int workloadPid = static_cast<int>(getpid());

	const fs::path portableHome = fs::temp_directory_path() / "pmon_steam_allcols_test_home";
	std::error_code removeEc;
	fs::remove_all(portableHome, removeEc);
	WritePortableSteamAppManifest_(portableHome);
	const ScopedHomeOverride portableHomeScope(portableHome);

	ses::SessionIpcListener listener(false);
	listener.Frame().Arbiter().SetPresentBasedLock(true);
	pmon::lin::test::ObservePresent(listener.Frame(), workloadPid, 0.0);
	REQUIRE(listener.Frame().LockedPresenterPid().has_value());

	ses::MeasurementBootstrap bootstrap;
	const ses::SessionLoadout plan = bootstrap.BuildDefaultLoadout(true, true);
	ses::CaptureSessionConfig config{};
	config.runOptions.supervisorLayout = ses::SessionSupervisorLayout::Supervisor;
	config.outputOptions.allFrameCsvColumns = true;

	cap::SessionControlWaiter control;
	ses::CaptureSessionWorkload workload(listener, plan, config, control);
	workload.OnPresenterLocked();

	REQUIRE(FrameExportHasStreamIdForCatalogId(workload, "#steam_app_id"));
	REQUIRE(FrameExportHasStreamIdForCatalogId(workload, "#steam_app_name"));
	REQUIRE(FrameExportHasStreamIdForCatalogId(workload, "#workload_name"));

	fs::remove_all(portableHome, removeEc);
}

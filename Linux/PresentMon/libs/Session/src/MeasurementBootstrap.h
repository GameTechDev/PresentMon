// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/SessionLoadout.h>

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>

#include <memory>

namespace pmon::lin::ses {
/// Short-lived coordinator used to query the catalog and plan the loadout before capture. It has no present source:
/// children connect only to the session's own IPC recorder.
class MeasurementBootstrap
{
public:
	MeasurementBootstrap();
	~MeasurementBootstrap();

	[[nodiscard]] pmon::lin::msr::StreamCatalog GetCatalog() const;
	[[nodiscard]] SessionLoadout BuildDefaultLoadout(bool includePresentMetrics, bool allFrameCsvColumns = false) const;

	MeasurementBootstrap(const MeasurementBootstrap&) = delete;
	MeasurementBootstrap& operator=(const MeasurementBootstrap&) = delete;
	MeasurementBootstrap(MeasurementBootstrap&&) noexcept = delete;
	MeasurementBootstrap& operator=(MeasurementBootstrap&&) noexcept = delete;
private:
	std::unique_ptr<pmon::lin::msr::StreamCoordinator> coordinator_;
};
} // namespace pmon::lin::ses

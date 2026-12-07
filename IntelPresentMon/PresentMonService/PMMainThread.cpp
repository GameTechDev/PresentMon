// Copyright (C) 2022 Intel Corporation
// SPDX-License-Identifier: MIT
#include "Logging.h"
#include "Service.h"
#include "ActionServer.h"
#include "PresentMon.h"
#include "FrameBroadcaster.h"
#include "..\ControlLib\TelemetryCoordinator.h"
#include "../Interprocess/source/Interprocess.h"
#include "CliOptions.h"
#include "Registry.h"
#include "GlobalIdentifiers.h"
#include <array>
#include <ranges>
#include <tdh.h>
#include "../CommonUtilities/IntervalWaiter.h"
#include "../CommonUtilities/win/Event.h"
#include "../CommonUtilities/log/IdentificationTable.h"

#include "../CommonUtilities/log/GlogShim.h"
#include "testing/TestControl.h"
#include "../Interprocess/source/act/ActionServerShutdown.h"


using namespace std::literals;
using namespace pmon;
using namespace svc;
using namespace util;
using v = log::V;


namespace
{
    void LoadNvidiaManifest_()
    {
        wchar_t path[MAX_PATH];
        if (GetModuleFileNameW(nullptr, path, (DWORD)std::size(path)) == 0) {
            pmlog_error("Failure to get path to service executable").no_trace().hr();
            return;
        }

        auto manifestPath = std::filesystem::path{ path }.parent_path() / L"ddETWExternal.xml";

        pmlog_dbg("Loading NVIDIA DisplayDriver manifest").pmwatch(manifestPath.string());

        auto manifestPathString = manifestPath.wstring();
        const auto status = TdhLoadManifest(manifestPathString.data());
        if (status != ERROR_SUCCESS) {
            pmlog_error(std::format(
                "Failure to load NVIDIA DisplayDriver manifest [{}], status {}",
                manifestPath.string(),
                status)).no_trace();
            return;
        }

        pmlog_dbg("Loaded NVIDIA DisplayDriver manifest").pmwatch(manifestPath.string());
    }
}


void EventFlushThreadEntry_(Service* const srv, PresentMon* const pm)
{
    if (srv == nullptr || pm == nullptr) {
        pmlog_error();
        return;
    }

    util::log::IdentificationTable::AddThisThread("etw-flush");

    // this is the interval to wait when manual flush is disabled
    // we still want to run the inner loop to poll in case it gets enabled
    const uint32_t disabledIntervalMs = 250u;
    // waiter interval will be set later before it is actually used; set 0 placeholder
    IntervalWaiter waiter{ 0. };
    // outer dormant loop waits for either start of process tracking or service exit
    while (true) {
        pmlog_verb(v::etwq)("Begin idle ETW flush wait");
        // if event index 0 is signalled that means we are stopping
        if (win::WaitAnyEvent(srv->GetServiceStopHandle(), pm->GetStreamingStartHandle()) == 0) {
            pmlog_dbg("exiting ETW flush thread due to stop handle");
            return;
        }
        pmlog_verb(v::etwq)("Entering ETW flush inner active loop");
        // read flush period here right before first wait
        auto currentInterval = (double)pm->GetEtwFlushPeriod().value_or(disabledIntervalMs) / 1000.;
        // otherwise we assume streaming has started and we begin the flushing loop, checking for stop signal
        while (!win::WaitAnyEventFor(0s, srv->GetServiceStopHandle())) {
            // use interval wait to time flushes as a fixed cadence
            pmlog_verb(v::etwq)("Wait on ETW flush interval (period)").pmwatch(currentInterval);
            waiter.SetInterval(currentInterval);
            waiter.Wait();
            // go dormant if there are no active streams left
            // TODO: GetActiveStreams is not technically thread-safe, reconsider fixing this stuff in Service
            if (!pm->HasLiveTargets()) {
                // the last live target can end by process exit without any untrack call, so
                // this is also where that transition is noticed: stop periodic log flushing and,
                // if that ended activity, let the idle check arm the working set trim. When the
                // last target exits the streaming-start event stays set until the present stream
                // moves past the exit, so this branch can repeat every flush period; only the
                // pass that actually ends activity reports it, so the trim timer is not re-armed
                if (pm->UpdatePeriodicLogFlushing()) {
                    pmlog_dbg("ETW flush loop entering dormancy due to 0 active streams");
                    pm->NotifyIdleTransition();
                }
                break;
            }
            if (auto flushPeriodMs = pm->GetEtwFlushPeriod()) {
                // flush events manually to reduce latency
                pmlog_verb(v::etwq)("Manual ETW flush").pmwatch(*flushPeriodMs);
                pm->FlushEvents();
                // update flush period
                currentInterval = *flushPeriodMs / 1000.;
            }
            else {
                pmlog_verb(v::etwq)("Detected disabled ETW flush, using idle poll period");
                // set a period here (low rate) to check for changes to the etw flush setting
                currentInterval = disabledIntervalMs / 1000.;
            }
        }
    }
}

void TelemetryThreadEntry_(Service* const srv, PresentMon* const pm, ipc::ServiceComms* const pComms)
{
    using util::win::WaitAnyEvent;
    using util::win::WaitAnyEventFor;

    try {
        util::log::IdentificationTable::AddThisThread("telemetry");
        pmlog_dbg("Starting telemetry thread");
        if (srv == nullptr || pm == nullptr || pComms == nullptr) {
            pmlog_error("Required parameter was null");
            return;
        }

        // GetDeviceUsageEvent() hands out one event per call site, created unsignaled on first
        // request. Get it once, before any client can exist, and use it for every wait below so
        // no usage change can be signaled to an event this thread is not waiting on.
        const auto hDeviceUsage = pm->GetDeviceUsageEvent();

        if (WaitAnyEvent(srv->GetClientSessionHandle(), srv->GetServiceStopHandle()) == 1) {
            pmlog_dbg("Exiting telemetry thread before initialization");
            return;
        }

        const auto MakeCoordinator = [pm] {
            return std::make_unique<pmon::tel::TelemetryCoordinator>(
                pm->GetGpuTelemetryPeriod(),
                clio::Options::Get().enableMockTelemetry,
                clio::Options::Get().mockTelemetryWithoutIdentity);
        };

        // devices and statics are registered to IPC once and stay valid for the life of the
        // service; the coordinator (and the GPU driver stack it loads) only lives while needed
        pmon::util::QpcTimer timer;
        pm->SetTelemetryResident(true);
        auto pCoordinator = MakeCoordinator();
        pCoordinator->RegisterDevicesToIpc(*pComms);
        pCoordinator->PopulateStaticsToIpc(*pComms);
        const auto registeredDevices = pCoordinator->GetDeviceIdentity();
        pmlog_info(std::format(
            "Finished populating telemetry introspection, {} seconds elapsed",
            timer.Mark()));
        // a rebuilt coordinator must be matched to the registered GPUs; if they could not all be
        // identified reliably, keep this coordinator for the life of the service instead
        const bool canReleaseCoordinator = registeredDevices.has_value();
        pm->NoteTelemetryCoordinatorReleasable(canReleaseCoordinator);
        if (!canReleaseCoordinator) {
            pmlog_warn("Telemetry coordinator will never be released on this system: not every GPU "
                "could be identified reliably (see the GPU identity warnings above). The vendor "
                "telemetry libraries stay loaded and keep their memory committed while idle; "
                "the working set is still trimmed.");
        }

        // after this long without any telemetry metric use, release the coordinator: the
        // vendor telemetry libraries (e.g. IGCL -> Level Zero -> graphics compiler) account
        // for tens of MB of private commit, and are rebuilt on the next metric use
        constexpr auto coordinatorReleaseDelay = 10s;
        // measured from the last telemetry use; usage events that carry no telemetry
        // (e.g. frame-only queries) do not push it out
        using Clock = std::chrono::steady_clock;
        auto releaseDeadline = Clock::now() + coordinatorReleaseDelay;

        // set when the coordinator went idle but could not be released
        bool coordinatorIdle = false;
        // a failed rebuild is retried while telemetry is still in use: a client polling an
        // existing query does not report its metric use again, so no usage event would arrive.
        // The delay backs off so a persistent failure does not wake (and log) too often.
        constexpr auto minRebuildRetryDelay = 2s;
        constexpr auto maxRebuildRetryDelay = 60s;
        std::optional<std::chrono::milliseconds> rebuildRetryDelay;

        IntervalWaiter waiter{ 0.1 };
        while (true) {
            pmlog_dbg("(re)starting telemetry idle wait");
            if (pCoordinator && !coordinatorIdle) {
                // single timeout (not a poll): wakes at most once per idle period
                const auto remaining = std::max(releaseDeadline - Clock::now(), Clock::duration::zero());
                const auto evt = WaitAnyEventFor(remaining,
                    hDeviceUsage, srv->GetServiceStopHandle());
                if (!evt) {
                    if (canReleaseCoordinator) {
                        pCoordinator.reset();
                        pm->NoteTelemetryCoordinatorReleased();
                        pmlog_info("Released telemetry coordinator after idle period");
                    }
                    else {
                        coordinatorIdle = true;
                        pmlog_info("Telemetry idle, but the telemetry coordinator cannot be released "
                            "on this system (not every GPU could be identified reliably); keeping "
                            "it loaded");
                    }
                    // the service may now be idle; if so the main thread trims the pages
                    // the driver stack left behind in the working set
                    pm->SetTelemetryResident(false);
                    continue;
                }
                if (*evt == 1) {
                    pmlog_dbg("telemetry received exit code, thread exiting");
                    return;
                }
            }
            else if (rebuildRetryDelay) {
                // wakes on a usage change, or retries the rebuild after the delay
                const auto evt = WaitAnyEventFor(*rebuildRetryDelay,
                    hDeviceUsage, srv->GetServiceStopHandle());
                if (evt && *evt == 1) {
                    pmlog_dbg("telemetry received exit code, thread exiting");
                    return;
                }
            }
            else if (WaitAnyEvent(hDeviceUsage, srv->GetServiceStopHandle()) == 1) {
                pmlog_dbg("telemetry received exit code, thread exiting");
                return;
            }

            auto pMetricUse = pm->GetDeviceMetricUsageSnapshot();
            if (!pMetricUse || !PresentMon::HasTelemetryUse(*pMetricUse)) {
                if (pCoordinator) {
                    pCoordinator->SetMetricUse({});
                }
                // nothing to rebuild for; the next telemetry use triggers a fresh attempt
                rebuildRetryDelay.reset();
                pmlog_dbg("received device usage event, but no telemetry device metrics were active");
                continue;
            }

            if (!pCoordinator) {
                try {
                    timer.Mark();
                    pm->SetTelemetryResident(true);
                    pCoordinator = MakeCoordinator();
                    pCoordinator->RemapToDeviceIdentity(*registeredDevices);
                    pm->NoteTelemetryCoordinatorRebuilt();
                    pmlog_info(std::format("Rebuilt telemetry coordinator, {} seconds elapsed",
                        timer.Mark()));
                    rebuildRetryDelay.reset();
                }
                catch (...) {
                    pCoordinator.reset();
                    pm->SetTelemetryResident(false);
                    rebuildRetryDelay = rebuildRetryDelay
                        ? std::min<std::chrono::milliseconds>(*rebuildRetryDelay * 2, maxRebuildRetryDelay)
                        : std::chrono::milliseconds{ minRebuildRetryDelay };
                    pmlog_error(util::ReportException("Failed rebuilding telemetry coordinator; will retry"))
                        .pmwatch(rebuildRetryDelay->count());
                    continue;
                }
            }
            else if (coordinatorIdle) {
                coordinatorIdle = false;
                pm->SetTelemetryResident(true);
                pmlog_dbg("resuming telemetry on the retained coordinator");
            }
            auto& coordinator = *pCoordinator;

            pmlog_dbg("entering telemetry active poll loop");
            while (!WaitAnyEventFor(0ms, srv->GetServiceStopHandle())) {
                if (WaitAnyEventFor(0ms, srv->GetResetPowerTelemetryHandle())) {
                    pmlog_warn("Telemetry provider reset requested; live telemetry reprobe is not yet implemented");
                }

                pMetricUse = pm->GetDeviceMetricUsageSnapshot();
                if (!pMetricUse || !PresentMon::HasTelemetryUse(*pMetricUse)) {
                    coordinator.SetMetricUse({});
                    releaseDeadline = Clock::now() + coordinatorReleaseDelay;
                    break;
                }

                const auto telemetryPeriodMs = pm->GetGpuTelemetryPeriod();
                coordinator.SetPollRate(telemetryPeriodMs);
                coordinator.SetMetricUse(*pMetricUse);
                coordinator.PollToIpc(*pMetricUse, *pComms);

                waiter.SetInterval(telemetryPeriodMs / 1000.);
                waiter.Wait();
            }
        }
    }
    catch (...) {
        pmlog_error(util::ReportException("Failure in telemetry loop"));
        // the coordinator was destroyed during unwinding; don't block idle trimming forever
        if (pm) {
            pm->SetTelemetryResident(false);
        }
    }
}



void PresentMonMainThread(Service* const pSvc)
{
    assert(pSvc);
    util::log::IdentificationTable::AddThisThread("pm-main");

    // these thread containers need to be created outside of the try scope
    // so that if an exception happens, it won't block during unwinding,
    // trying to join threads that are waiting for a stop signal
    std::jthread telemetryThread;

    try {
        LoadNvidiaManifest_();

        // alias for options
        auto& opt = clio::Options::Get();
        const auto& reg = Reg::Get();
        const auto frameRingSamples = opt.frameRingSamples.AsOptional().value_or(
            reg.frameRingSamples.AsOptional()
                .transform([](auto val) { return (size_t)val; })
                .value_or(*opt.frameRingSamples));
        const auto telemetryRingSamples = opt.telemetryRingSamples.AsOptional().value_or(
            reg.telemetryRingSamples.AsOptional()
                .transform([](auto val) { return (size_t)val; })
                .value_or(*opt.telemetryRingSamples));

        // spin here waiting for debugger to attach, after which debugger should set
        // debug_service to false in order to proceed
        for (auto debug_service = opt.debug; debug_service;) {
            if (WaitForSingleObject(pSvc->GetServiceStopHandle(), 0) != WAIT_OBJECT_0) {
                Sleep(100);
            }
            else {
                return;
            }
        }

        if (opt.timedStop) {
            const auto hTimer = CreateWaitableTimerA(NULL, FALSE, NULL);
            const LARGE_INTEGER liDueTime{
                // timedStop in ms, we need to express in units of 100ns
                // and making it negative makes the timeout relative to now
                // (positive value indicates an absolute timepoint)
                .QuadPart = -10'000LL * *opt.timedStop,
            };
            struct Completion {
                static void CALLBACK Routine(LPVOID pSvc, DWORD dwTimerLowValue, DWORD dwTimerHighValue) {
                    static_cast<Service*>(pSvc)->SignalServiceStop();
                }
            };
            if (hTimer) {
                SetWaitableTimer(hTimer, &liDueTime, 0, &Completion::Routine, pSvc, FALSE);
            }
        }

        // create service-side comms object for transmitting introspection data to clients
        std::unique_ptr<ipc::ServiceComms> pComms;
        try {
            pmlog_dbg("Creating comms with shm prefix: ").pmwatch(*opt.shmNamePrefix);
            pComms = ipc::MakeServiceComms(*opt.shmNamePrefix,
                frameRingSamples,
                telemetryRingSamples);
            pmlog_info("Created comms with introspection shm name: ")
                .pmwatch(pComms->GetNamer().MakeIntrospectionName());
        }
        catch (const std::exception& e) {
            LOG(ERROR) << "Failed making service comms> " << e.what() << std::endl;
            pSvc->SignalServiceStop(-1);
            return;
        }
        // create comms wrapper for managing frame data segments
        FrameBroadcaster frameBroadcaster{ *pComms };

        // container for session object
        PresentMon pm{ frameBroadcaster, !opt.etlTestFile };

        // Start named pipe action RPC server (active threaded)
        auto pActionServer = std::make_unique<ActionServer>(pSvc, &pm, opt.controlPipe.AsOptional(),
            opt.controlPipeAllowAuClients);

        try {
            telemetryThread = std::jthread{ TelemetryThreadEntry_, pSvc, &pm, pComms.get() };
        }
        catch (...) {
            LOG(ERROR) << "failed creating telemetry thread" << std::endl;
        }

        // start thread for manual ETW event buffer flushing
        std::jthread flushThread{ EventFlushThreadEntry_, pSvc, &pm };

        // communication controller for testing purposes
        std::unique_ptr<pmon::svc::testing::TestControlModule> pTcm;
        if (opt.enableTestControl) {
            pTcm = std::make_unique<pmon::svc::testing::TestControlModule>(&pm, pSvc, pActionServer.get());
        }

        // check trace sessions on request while waiting for service stop event
        if (const auto hIdleTrim = pm.GetIdleTrimHandle()) {
            // also trim the working set once after startup and after each transition to idle;
            // the timer is one-shot, so this thread still sleeps indefinitely while idle
            pm.NotifyIdleTransition();
            while (true) {
                const auto signaled = util::win::WaitAnyEvent(pSvc->GetServiceStopHandle(),
                    pm.GetCheckTraceSessionsHandle(), hIdleTrim);
                if (signaled == 0) {
                    break;
                }
                if (signaled == 1) {
                    pm.CheckTraceSessions();
                }
                else {
                    pm.TrimWorkingSetIfIdle();
                }
            }
        }
        else {
            while (util::win::WaitAnyEvent(pSvc->GetServiceStopHandle(), pm.GetCheckTraceSessionsHandle()) == 1) {
                pm.CheckTraceSessions();
            }
        }

        // Drain the action server while PresentMon, ETW, and the broadcaster are still alive.
        // StopTraceSessions runs only after the runner has been joined.
        pTcm.reset();
        pmon::ipc::act::JoinActionServerThenStopTraces(*pActionServer, [] {}, [&] {
            pActionServer.reset();
        }, [&] {
            pm.StopTraceSessions();
        });
        // wait for the telemetry threads to exit
        if (telemetryThread.joinable()) {
            telemetryThread.join();
        }
    }
    catch (...) {
        LOG(ERROR) << "Exception in PMMainThread, bailing" << std::endl;
        if (pSvc) {
            pSvc->SignalServiceStop(-1);
        }
    }
}

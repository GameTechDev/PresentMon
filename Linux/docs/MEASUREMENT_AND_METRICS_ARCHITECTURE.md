# Measurement and metrics architecture

Design authority for PresentMon-Linux: observation, device correlation, aggregation, session orchestration, and export. Maps to `PresentMon/libs/` and each module’s public headers under `include/<Module>/`.

Registry resolve runs on the **per-workload** `StreamCoordinator` at first **`GetStreamCatalog()`** / **`SubscribeToStreams`** using PresentMon’s own **`WorkloadPid`** for discovery probes. Primaries mark **`ProviderStreamCatalogEntry::available`**; only available rows get **`streamId`** in the merged catalog. **`CaptureSessionWorkload::ApplyLoadoutSubscriptions`** (start of **`RunEpisode`**) subscribes the loadout to **`FrameRecordCollector`** and **`SegmentSummaryAccumulator`** after presenter lock when required. Frame rows are gated with **`CaptureSessionSegment::BeginRecording`** / **`EndRecording`** (**`FrameRecordCollector::SetFrameRecordingEnabled`**). Locked presenter PID comes from the Frame channel's **`PresenterArbiter`** (through **`IPresentSource`**); static **`#workload_pid`** follows activation.

---

## Purpose

PresentMon-Linux collects time-stamped **stream events** (mostly **measurements**) during a recording session and exports:

- **Per-frame CSV** (`<outname>_frames.csv`) on every successful capture
- **Session text report** on stdout; optional `<outname>_summary.txt` with `--summary`

Capture is driven by a **Vulkan loader layer** in the target game process (present IPC to the recorder provider in `presentmon`). Session can **spawn a child** with layer environment variables (standalone benchmarks, explicit Steam wrapper chains) or run **Steam daemon mode** (`--steam`): launch the Steam client with the same layer env and wait for games started from Steam (UI or `steam -applaunch`). See [Session launch modes](#session-launch-modes).

There is no separate fixed-interval telemetry CSV. Observations use one **`StreamEvent`** model on **`IEventSink`**; aggregation and reporting consume events and derived frame artifacts, not parallel telemetry struct pipelines.

### Design goals

1. **Registry at coordinator creation** — String catalog ids; **endpoint probe** at resolve using PresentMon’s own **`WorkloadPid`** for path availability; **`StreamId`** stable for that coordinator instance. Session destroys the coordinator between Steam game episodes; capture recorder owns presenter lock.
2. **Supported vs available** — Each primary reports metrics it **supports** and, after best-effort probing, which are **available** per **provider device**. The coordinator merges availability for consumers; only **available** streams enter the activatable registry (**`streamId`** on catalog leaves). **`GetStreamCatalog()`** also lists unavailable primaries with **no `streamId`**.
3. **Unified events** — Push and polled sources share **`StreamEvent`** (timestamp, optional **`StreamPayload`** payload, and ids; see [Event model](#event-model)). Non-measurement stream events (e.g. future association/control) may use the same envelope without a scalar sample.
4. **Single scalar per event** — No wide fixed sample structs in the product path; aggregation uses **maps keyed by catalog id** where needed.
5. **Provider-owned semantics** — Primaries own I/O, counter math, and **provider device** definitions; they do not use **`LogicalDeviceId`**. Cross-stream derived metrics live in **`Providers/DerivedCore`** only.
6. **Logical devices from merge** — **`LogicalDeviceId`** values are assigned by the coordinator when merging **provider devices** (equivalence on **`DeviceFingerprint`**, typically PCI BDF). Overlap by **priority** on the same adapter. System, present, and workload streams are device-less.
7. **Per-measurement rates** — **`PollScheduler`**; no requirement to bundle measurements into one tick struct.
8. **Activation on demand** — Coordinator enables streams from **`SubscribeToStreams`** (after registry resolve); derived upstreams activate inside the coordinator when outputs are subscribed.
9. **Public vs private** — **Metrics** are public measurements exported via aggregation/reporting; private ids are derived inputs only. **Sibling libs** see only each module’s `include/<Module>/` tree (see [Header visibility](#header-visibility-and-cmake-include-discipline)).
10. **Session orchestration** — **`PresentMon/libs/Session/`** owns process launch (spawn child or Steam daemon), layer/loadout wiring, and capture timing; Measurement owns semantics, discovery, and routing. **Multi-GPU:** Measurement exposes all adapters providers discover; Session **selects one logical GPU** for telemetry (opaque to CLI/UI) and subscribes with that **`LogicalDeviceId`**; coordinator **activates only subscribed `(catalogId, logicalDeviceId)` bindings**.
11. **Display-only overlay**: the overlay never displays a value it measured itself. Providers measure; **Aggregation** (**`QueryEngine`**, **`ChainRouter`**) computes every statistic the panel shows; **`OverlayRecorder`** polls and publishes series to the injected framework; the overlay only formats and draws what it receives. See [Overlay display data](#overlay-display-data).

---

## Library layout

| Directory | CMake target | API namespace | Role |
| --- | --- | --- | --- |
| `PresentMon/libs/Measurement/` | `pmon_msr_core`, `pmon_provider_*` | `pmon::lin::msr` | Coordinator, registry, PollScheduler, providers |
| `PresentMon/libs/Aggregation/` | `pmon_aggregation` | `pmon::lin::agg` | **`FrameRecordCollector`**, **`FrameRecord`**, **`SegmentSummary`**, **`SegmentSummaryAccumulator`**, **`QueryEngine`**, **`ChainRouter`** (overlay windowed stats; see [Overlay display data](#overlay-display-data)) |
| `PresentMon/libs/Overlay/` (recorder: `OverlayRecorder.h`, `OverlayChannelHandler`) | `pmon_overlay_recorder` | `pmon::lin::ovl` | **`OverlayRecorder`**: polls **`QueryEngine`**, publishes overlay series over IPC (**`SessionIpcListener`** owns it with `--overlay`) |
| `PresentMon/libs/Session/` | `pmon_session` | `pmon::lin::ses` | **`RunCaptureCommand`**, **`CaptureSession`**, **`CaptureSessionWorkload`**, **`SessionActivation`**, supervisor spawn, timing controllers |
| `PresentMon/libs/Reporting/` | `pmon_reporting` | `pmon::lin::rpt` | Segment frame CSV, segment summary (stdout + optional file), **`TelemetrySummaryCsvWriter`** (library-only) |
| `PresentMon/libs/Ipc/` | `pmon_ipc` | `pmon::lin::ipc` | Shared injected framework/recorder transport: packet framing, handshake, **`ClientRuntime`** (injected framework), and **`RecorderReactor`** (recorder) |
| `PresentMon/libs/Measurement/Providers/PresentProvider/` | `pmon_present_proto`, `pmon_provider_present`, `pmon_injected_module_present_vulkan` | `pmon::lin::msr::present` | API-neutral Frame channel payloads, **`PresenterArbiter`**, **`FrameChannelHandler`**, **`PresentRecorderProvider`**; injected half in `module/vulkan/`: **`VulkanPresentAdapter`** (Vulkan adapter, `msr::present::vk`, which emits Frame-channel records itself) |
| `PresentMon/libs/InjectedFramework/vulkan/` | `pmon_vulkan_layer_core` | `pmon::lin::vlay` | API-neutral Vulkan core: intercept table and resolvers, VUL dispatch tables, **`IVulkanAdapter`** / **`AdapterRegistry`** (hook subscriptions), stable context/surface identities, edit builders, layer log |
| `PresentMon/libs/Overlay/` | `pmon_overlay_session`, `pmon_overlay_proto`, `pmon_injected_module_overlay_vulkan` | `pmon::lin::ovl` | Overlay session (panel on `pmon_ui`; displays recorder data only, never measures or aggregates), Overlay channel payloads and endpoints (`OverlayProto.h`), **`VulkanOverlayAdapter`** renderer |
| `PresentMon/apps/Console/` | `presentmon` | `pmon::lin::cli` (options) | CLI → **`CaptureSessionConfig`** / **`RunCaptureCommand`** |
| `PresentMon/shared/VulkanLayer/` | `pmon_vulkan_layer` (SHARED) | `pmon::lin::vlay` | Loader **`LayerShim.cpp`**, composition root **`InjectedModuleComposition.cpp`**, layer manifest |

**CommonUtilities** (`pmon_common_utilities`) provides logging, clocks, generic file/string helpers, generic process/group checks, and the reusable CLI framework. It does **not** recorder measurement endpoint discovery, sysfs node semantics, or catalog-specific permission copy.

**Providers/Common** (`pmon_provider_common`, namespace `pmon::lin::pcom`) holds **vendor-neutral** shared code: proc/meminfo/fdinfo token **Parse**, and **ReusableTextFile** for poll I/O. Intel-specific sysfs/fdinfo gather and RAPL permission hints live in **`pmon_provider_intel_rapl`** and **`pmon_provider_intel_fdinfo`** beside their primaries. RAPL permission guidance is logged at provider discovery (`LogIntelRaplPermissionHintOnce`); only product code under **`IntelRaplProvider/`** may include **`IntelRaplPermission.h`**. Unit tests may include it to stub the probes.

---

## Header visibility and CMake include discipline

Sibling libraries under `PresentMon/libs/` (**CommonUtilities**, **Measurement**, **Aggregation**, **Session**, **Reporting**) may `#include` another module only via that module’s **public** tree:

```text
PresentMon/libs/<Module>/include/<Module>/…
```

Implementation-private headers live beside `.cpp` files under `src/` (quoted includes). There is no `src/include/<Module>/` mirror and no separate `Providers/include/` aggregate for Measurement.

| CMake target | Include propagation |
| --- | --- |
| `pmon_msr_core` | **PUBLIC** → `Measurement/include/` only |
| `pmon_msr_internal` | **INTERFACE** → `Measurement/src/` + provider `src/` dirs (Measurement core + providers + unit tests + `pmon_vulkan_layer` only) |
| `pmon_provider_*` | **PRIVATE** → own provider `src/` via `pmon_msr_internal` only; no **PUBLIC** export of provider `src/` |
| `pmon_provider_common` | **PRIVATE** → `Providers/Common/src/`; **PUBLIC** link → `pmon_common_utilities` / spdlog only (not `Measurement/src/`) |
| `pmon_aggregation`, `pmon_reporting` | **PUBLIC** → own `include/`; **`pmon_reporting`** links **`pmon_aggregation`** (frame CSV uses **`rpt::CaptureSegmentFramePackage`**; summary uses **`agg::SegmentSummary`**) |
| `pmon_session` | **PUBLIC** → `Session/include/` only |
| `pmon_session_internal` | **INTERFACE** → `Session/src/` (Session implementation + unit tests only) |

Cross-lib Measurement API explicitly promoted into public `include/Measurement/` includes:

- Coordinator surface: **`StreamCoordinator`**, **`IEventSink`**, **`StreamEvent`** and id types (**`EventId`**, **`StreamId`**, **`GroupId`**, **`ActivityId`**, **`TimestampNs`**), **`LogicalDeviceId`**, **`LogicalDeviceDescriptor`**, **`StreamCatalog`** (including export metadata on **`CatalogStreamEntry`**)

That tree is intentionally minimal (12 headers); everything else under Measurement—including **`StreamRegistry`**, the stream provider bases, IPC transport, and **`StreamEventIds`**—is **`pmon_msr_internal`** only. **`IStreamProvider`** is declared in the public **`StreamCoordinator.h`** header, so it is visible to consumers of that header. Runtime catalog strings: **`presentmon list-streams`**.

Present events travel over the **Frame channel** of the shared IPC library (**`pmon_ipc`**); their API-neutral payloads live in **`Measurement/Present/PresentProto.h`** (`pmon_present_proto`, header-only, linked by both the layer and the recorder). Session builds the child environment through **`ses::inj::IInjectionMethod`** (the Vulkan method, whose loader edits come from **`vlay::ses`** in **`InjectedFramework/vulkan/session/`**) applied through **`ses::inj::EnvironmentBuilder`**, plus **`PMON_IPC_SOCKET`**.

Coordinator implementation (**`StreamCoordinatorImpl`**), **`ProviderFactoryRegistry`**, provider bases under **`Providers/Common`**, **`PollScheduler`**, and gather/parse helpers are also on **`pmon_msr_internal`** (see above). **`Measurement/src/`** owns coordinator glue (including the factory registry and **`CreateCoreStreamProviders`**). **`Providers/Common`** is for shared **provider authoring** only—not coordinator singletons like the factory registry (exception: **`StreamCoordinatorImpl`** still includes the Vulkan present recorder concretely; see [Vulkan present recorder](#vulkan-present-recorder-intentional-special-case)).

Optional CI guard: [`scripts/check-lib-include-boundaries.sh`](../scripts/check-lib-include-boundaries.sh).

```mermaid
flowchart LR
  subgraph public [Public include only across libs]
    CU[CommonUtilities/include]
    MSRp[Measurement/include]
    AGG[Aggregation/include]
    SES[Session/include]
    RPT[Reporting/include]
  end
  MSRp --> AGG
  MSRp --> SES
  AGG --> SES
  AGG --> RPT
  MSRp --> RPT
  SES --> RPT
  CU --> MSRp
  CU --> SES
```

---

## System components

### Metric

A **metric** is a **public measurement** — an **available** stream that Session may subscribe to and that Aggregation/Reporting may export.

### Overview

| Component | Role |
| --- | --- |
| **Measurement** | Primary and derived providers, **`StreamCoordinator`**, **`PollScheduler`**, event routing to **`IEventSink`** subscribers |
| **Aggregation** | Correlate presents into **`FrameRecord`**; **hold-last-value** telemetry into **`associatedMetrics`**; **`SegmentSummaryAccumulator`** builds **`SegmentSummary`** (`StreamStats` per **`StreamId`**); **`QueryEngine`** + **`ChainRouter`** for configurable windowed overlay statistics. **All averaging and statistical processing for the overlay happens here, never in the overlay or the target process.** |
| **Reporting** | **`WriteCaptureSegmentFrameCsv`**, **`WriteCaptureSegmentSummary`** / **`FormatSessionReport`**; columns from **`frameExportCatalog`** |
| **Session** | **`RunCaptureCommand`**, **`CaptureSession::RunCaptureLoop_`**, per-workload **`StreamCoordinator`**, **`CaptureSessionSegment`** sinks, loadout in **`SessionActivation`** |
| **PollScheduler** | Provider poll wakes; owned by coordinator on a **background thread** |

### Data flow

```mermaid
flowchart LR
  subgraph meas [Measurement]
    Prov[Primary providers]
    Coord[StreamCoordinator]
    DerProv[Derived providers]
    Prov --> Coord
    Coord -.-> DerProv
    DerProv --> Coord
  end
  subgraph agg [Aggregation]
    FRC[FrameRecordCollector]
  end
  subgraph out [Reporting]
    FCSV[Frame CSV]
    FSUM[Session report]
  end
  Coord --> FRC
  FRC --> FCSV
  FRC --> FSUM
  SES[Session] -.-> Coord
  SES -.-> FRC
  PS[PollScheduler] --> Prov
```

**Primary path:** Measurement → **`FrameRecordCollector`** → Reporting.

**Display path (`--overlay`):** Measurement -> **`QueryEngine`** (Aggregation) -> **`OverlayRecorder`** poll thread -> Overlay channel series records -> injected framework **`SeriesStore`** -> overlay (display only). See [Overlay display data](#overlay-display-data).

Session does not replace coordinator routing; **`AppendSubscriptionsFromLoadout`** batches **`SubscribeToStreams`** for the loadout and runs the chosen [launch mode](#session-launch-modes).

### Planned extensions (not implemented)

- Trace record/playback between primaries and coordinator
- General windowed aggregation (configurable percentiles, thresholds, delayed windows) beyond what **`QueryEngine`** already provides for the overlay ([Overlay display data](#overlay-display-data))
- Dynamic provider `.so` loading
- Coordinator IPC routing (ring buffer / shared memory)
- CLI wiring for **`TelemetrySummaryCsvWriter`**; realtime console readouts
- Optional relocation of PollScheduler ownership

---

## Layer stack

```mermaid
flowchart TB
  subgraph prov [Provider static libs]
    Proc[Proc]
    Rapl[RAPL]
    Fdinfo[Fdinfo]
    Vk[VulkanPresentAdapter]
    Der[DerivedCore]
  end
  PS[PollScheduler]
  PS --> prov
  prov --> MC[StreamCoordinator]
  MC <-->|subscribe emit| Der
  MC --> FRC[Aggregation FrameRecordCollector]
  FRC --> RPT[Reporting]
  SES[Session] -.-> MC
  SES -.-> FRC
  SES -.-> RPT
```

---

## Core vocabulary

### Measurement vs stream

| Term | Meaning |
| --- | --- |
| **Measurement** | A **value or timestamp** (or static string gauge) describing a characteristic or action of the system or workload — the **semantic sample**, not the routing handle. Sample typing lives in **`StreamPayload`** (**`StreamEvent.h`**); one-shot reads use **`QueryStaticStream`**. |
| **Stream** | An **available, resolved, subscribable** source of **`StreamEvent`** rows: catalog **`catalogId`**, optional **`LogicalDeviceId`**, poll period, session-stable **`StreamId`** after post-ready resolve, and **`StreamDelivery`** (event vs static) on catalog rows (**`StreamCatalog.h`**). Provider plugins, registry, bindings, and coordinator activation use **Stream** naming (e.g. **`IStreamProvider`**, **`StreamRegistry`**, **`ResolvedStreamBinding`**). |
| **Metric** | Public catalog stream / measurement that is **available** after probe and eligible for Session subscribe and Aggregation/Reporting export |
| **StreamEvent** | Hot-path envelope on **`IEventSink`**: ids + timestamp + payload. **Most** events today carry a **`StreamPayload`** in **`value`**; future events (e.g. group/activity association) may be non-measurement while still using **`StreamEvent`**. |

| Term | Meaning |
| --- | --- |
| **Catalog id** | Stable **`#` string id** for a quantity or stream kind (declared on each provider discovery row; listed via **`presentmon list-streams`**) |
| **ActivityId** | Session-local id on **`StreamEvent`** shared by activity legs (e.g. **`#present_start_ms`** / **`#present_end_ms`**); **0** = unused |
| **FrameRecord** | One correlated frame: present timing fields + optional **`swapchainHandle`** + **`associatedMetrics`** (`unordered_map<StreamId, StreamPayload>`) |
| **SegmentSummary** | Per-segment rollup: **`byStream` → `StreamStats`** keyed by **`StreamId`** (`percentiles` map: fraction → value), plus **`catalogByStreamId`** and **`SegmentContext`** |
| **SessionResult** | **`captureFrameCount`**, frame records, session metadata, errors |
| **StreamCoordinator** | Merge provider devices, merge availability, route events, activate/deactivate from subscriptions; **`QueryStaticStream`** resolves **`StreamDelivery::Static`** catalog rows (primaries implement binding-level static read via **`IStreamProvider::QueryStaticStream`**) |
| **PollScheduler** | Merged wake times for provider poll handlers |
| **Provider device** | A primary’s view of a measurable scope: optional **`DeviceFingerprint`** (GPU) or device-less (system/workload). Primaries emit provider devices independently; they never depend on another provider for device definitions. |
| **Supported** | A catalog id a provider implementation knows how to measure for a given provider device (capability). |
| **Available** | A supported catalog id whose endpoints passed **best-effort probe** at **target ready** for that provider device. Unavailable rows may carry a diagnostic reason internally (design-only; optional future exposure on **`StreamCatalog`**). |
| **Target ready** | For **discovery**, PresentMon’s own PID probes path availability at **`ResolveRegistry`**. For **activation** and workload-scoped static reads, the locked presenter **`WorkloadPid`** from the **`IPresentSource`** (Frame channel) when set. |
| **Resolved stream** | A registry row with session-stable **`StreamId`**, **`catalogId`**, optional **`LogicalDeviceId`**, after post-ready resolve. |
| **Available stream** | A resolved stream whose primary (or derived chain) passed availability; listed by **`GetStreamCatalog()`**. |

**WorkloadPid** is discovered inside Measurement from the Frame channel, not passed from Session on subscribe. **Spawn mode:** the first **`ContextObserved`** (sent on **`vkCreateDevice`**) sets the presenter PID. **Steam daemon mode:** the arbiter ignores contexts for lock-on; the first qualifying **`PresentObserved`** from a non-denylisted process sets **`WorkloadPid`** (see [Presenter binding](#presenter-binding-spawn-vs-steam-daemon)). Session tracks the **direct child** PID (spawn target or Steam client) and uses layer-reported **workload PID** for proc/fdinfo scope and autokill—not via a public coordinator “presenter PID” API.

**Logical devices** apply to **GPU** measurements only (PCI-correlated adapters after coordinator merge). **System** metrics (CPU, RAM, swap, RAPL, coretemp, …), **present**, and **workload** `/proc` streams are **device-less** (no **`LogicalDeviceId`**, no fingerprint on the provider device). Device attribution on events is keyed by **`StreamId`** (decode inside Measurement via the registry).

---

## Measurement layer

### Event model

Public types live under `PresentMon/libs/Measurement/include/Measurement/`. The canonical hot-path type is **`StreamEvent`** in **`StreamEvent.h`** (there is no separate legacy event struct in the public tree).

```text
StreamEvent {
  eventId     : EventId
  groupId     : GroupId       // process-wide frame/group correlation; 0 = unused
  activityId  : ActivityId   // process-wide activity instance (e.g. present start/end pair); 0 = unused
  streamId    : StreamId      // opaque subscribed stream handle
  timestampNs : TimestampNs   // CLOCK_MONOTONIC; 0 when a provider has no sample time
  value       : StreamPayload (double | uint64 | uint32 | int32 | string)
}
```

For **measurement** streams, **`value`** holds the sample. Future **non-measurement** **`StreamEvent`** kinds may ignore or reinterpret **`value`**; association-style events are expected to use ids on the envelope rather than a parallel event type.

**`IEventSink::OnEvent(const StreamEvent&)`** is the only subscriber callback. Every catalog stream emits the same shape: providers set **`timestampNs`** from the sample clock (poll time or present IPC time). The Vulkan present path emits **`#swapchain_handle`** on the same **`GroupId`** as present timing with the present timestamp (end of the measured present interval when available) and a **`uint64`** handle in **`value`**, so Aggregation can attach **`FrameRecord::swapchainHandle`** and **`ChainRouter`** can score swap chains by present time without a separate annotation event type. **`#present_start_ms`** and **`#present_end_ms`** share a non-zero **`ActivityId`** allocated at emit time so interleaved start/end events pair unambiguously; other streams leave **`activityId`** at **0**.

Hot-path routing and subscriptions match on **`StreamId`** only (no parallel annotation vs measurement channel).

#### ActivityId

**`ActivityId`** correlates events that belong to one **activity instance**—typically a pair such as **`#present_start_ms`** / **`#present_end_ms`**, but usable for longer sequences. When overlapping activities interleave on the timeline (e.g. start₁, start₂, end₁, end₂), matching “next end after start” is ambiguous; the same non-zero **`ActivityId`** on both legs removes that ambiguity.

Rules:

- **`activityId`** is set when the provider emits the event and is not updated afterward; each event belongs to at most one activity.
- **0** means none / unused (default for polls, derived metrics, swapchain handle, and other non-activity streams).
- **`GroupId`** still bundles frame-scoped measurements (present timing auxiliaries, swapchain handle, derived fps on that group). **`ActivityId`** is finer-grained pairing for activity legs; a frame **`GroupId`** may carry several **`ActivityId`** values over time, and present start/end share one **`ActivityId`** per present while sharing the frame **`GroupId`** with **`#time_in_present_ms`** and **`#swapchain_handle`**.

Allocation is process-wide (like **`GroupId`** / **`EventId`**) and does not reset between coordinator activation passes. Counters live in process-wide atomics (`StreamEventIds`), so concurrent producers allocate unique ids without sharing coordinator lifecycle state.

Hot-path code uses **`StreamId`** only (not catalog strings or internal registry types). Session maps **`StreamId`** to catalog ids from the loadout at subscribe time.

### Event delivery concurrency

Measurement does **not** serialize all **`StreamEvent`** delivery on one global lock. IPC present ingest, poll scheduler wakes, and derived emissions may overlap in time. Guarantees:

| Layer | Synchronization | Role |
| --- | --- | --- |
| **`StreamCoordinatorImpl::resolveMutex_`** | `std::recursive_mutex` | Registry resolve, subscription records, and provider activation/deactivation orchestration (not fan-out). |
| **`PollScheduler`** | callback gate + `std::mutex` | Activation takes the callback gate while provider lifecycle state changes; the scheduler rechecks cancellation after acquiring the gate. |
| **`CoordinatorRouterSink::routeMutex_`** | `std::shared_mutex` | Primary dispatch holds shared access for derived pre-sinks and subscriber fan-out. Route rebuild and provider reconfiguration take exclusive access and block until in-flight fan-out releases shared locks. |
| **`StreamEventIds`** | `std::atomic` counters | **`EventId`**, **`GroupId`**, **`ActivityId`** allocation across concurrent producers. |
| **`FrameRecordCollector`** | `std::mutex` | All collector mutation and **`Records()`** snapshot. |
| **`SegmentSummaryAccumulator`** | `std::mutex` | Rollups and **`BuildSummary()`**. |
| **`DerivedStreamProviderBase`** | `std::mutex` | Upstream **`OnEvent`** handling (derived outputs). |

**`IEventSink`** contract: implementations may see concurrent **`OnEvent`** from **different** **`StreamId`** values. Delivery for a **single** **`StreamId`** is serial in production: present fields run on one IPC thread, poll callbacks run on one scheduler thread, and activation pauses scheduler callbacks before synchronous bootstrap sampling. Aggregation sinks still synchronize internally.

Providers emit through **`CoordinatorRouterSink`**, which runs derived pre-sinks for one primary event before fan-out to subscribers on that same call stack (per event, not globally ordered across events).

### StreamCoordinator (public API)

| API | Role |
| --- | --- |
| **`CreateWithCoreProviders(IPresentSource*)`** | Core providers + PollScheduler; binds the present source to the present provider; registry resolve runs immediately after wiring |
| **`GetStreamCatalog()`** | **`StreamCatalog`**: **`global`** leaves plus **`devices[]`** (**`CatalogStreamEntry`**: **`catalogId`**, **`delivery`**, optional **`streamId`** when resolved/sampleable). Unavailable primaries have **no `streamId`**. |
| **`SubscribeToStreams(span<StreamSubscribeRequest>, IEventSink&)`** | Batch subscribe then **one** activation pass (Session loadout). Each request carries catalog id, optional device scope, optional poll period. Subscriptions live until the coordinator is destroyed. |

**`ses::SessionIpcListener`** (Session-owned): one **`ipc::RecorderReactor`** with the **`FrameChannelHandler`** (presenter lock via **`PresenterArbiter`**, present ingest to the present provider), with `--overlay` an **`ovl::OverlayRecorder`** (overlay channel handler, **`QueryEngine`** subscription, series publication), and with `--enable-snapshot` (or `--agent-mode`) the Inspection channel handler. Frame, Overlay, and Inspection share this capture listener; the Agent snapshot service uses a separate same-user listener.

Public discovery types: **`StreamCatalog`**, **`LogicalDeviceDescriptor`** (includes **`LogicalDeviceId`**), and per-row export fields on **`CatalogStreamEntry`** (`csvColumnName`, `exportOrdinal`, visibility, **`valueFormat`**, **`pollSchedule`**, correlation role). Catalog id strings are owned by providers (literals beside discovery); use **`list-streams`** for the resolved catalog (tab-separated, including value kind/unit/scales and poll settings via **`StreamCatalogDescribe`**). **`StreamRegistry`**, resolve keys, stream binding, **`ProviderDeviceId`**, **`WorkloadPid`**, and upstream catalog edges are **`pmon_msr_internal`** only; derived upstream requirements are satisfied inside **`StreamCoordinatorImpl`** during activation (callers subscribe only to the catalog ids they want delivered).

Implementation-only on **`pmon_msr_internal`**: **`StreamCoordinatorImpl`**, **`CatalogAvailabilityResolver`**, **`IStreamProvider`** (including **`IDerivedStreamProvider`**), **`ProviderFactoryRegistry`** / **`RegisterPrimaryStreamProvider`** / **`RegisterDerivedStreamProvider`** (under **`Measurement/src/`**), **`PollScheduler`**, **`DeviceFingerprint`**. Shared provider bases **`StreamProviderBase`** and **`DerivedStreamProviderBase`** live under **`Providers/Common`** (`pmon_provider_common`).

### Primary vs derived

| Group | Behavior |
| --- | --- |
| **Primary** | I/O or push ingest → coordinator |
| **Derived** | Subscribe to coordinator events → emit back (DerivedCore for cross-stream public metrics) |

DerivedCore examples: `#present_instant_fps` from `#present_end_ms`; GPU clock load % from current/max hwmon gauges.

**Derived upstream catalog ids** are declared on each derived provider row (`inputCatalogIds`). **`StreamCoordinatorImpl`** expands and activates them during **`ReconcileActivation_`** whenever a derived stream is subscribed; Session and other clients list only the metrics they want in output and do not pre-expand loadouts. Derived rows enter the registry only when **`CatalogAvailabilityResolver`** confirms **available** upstream primaries (see [Registry resolve](#registry-resolve)).

### Provider discovery and availability

Registry resolution runs once per coordinator, but provider discovery/probing may run again while materializing workload-scoped static streams and refreshing the catalog after presenter lock. Primaries initially probe with a **discovery `WorkloadPid`** equal to PresentMon’s process id (path availability under **`/proc`**, sysfs, fdinfo directory readability). **Activation** and workload-scoped static queries use the **presenter `WorkloadPid`** from Vulkan IPC when known.

**Primary providers**

- Each primary returns **provider devices** and, for each device, catalog entries the provider **supports** (implementation capability).
- At coordinator **resolve**, each primary performs **best-effort endpoint probing** (sysfs, `/proc`, fdinfo, layer IPC, etc.) with discovery context using PresentMon’s **`WorkloadPid`** (self pid).
- Each supported entry is marked **available** or not for that provider device. Probing is provider-local; primaries do not consult **`LogicalDeviceId`** or other providers’ device lists.

**Independence rule:** Intel GPU metrics use **driver-scoped primaries** (`intel_fdinfo_i915`, `intel_fdinfo_xe`, `intel_hwmon_i915`, `intel_hwmon_xe`, `intel_xe_gt_clock`) plus the static **`intel_drm_memory`** provider. Each primary discovers render nodes or hwmon instances for one DRM driver (`i915` or `xe`) and contributes catalog rows keyed by PCI BDF. The coordinator merges rows with the same **`DeviceFingerprint`** and picks one winner per **`catalogId`** by priority (fdinfo and DRM memory 20, xe GT core clock 16, hwmon 15). DRM memory queries i915/Xe memory regions for total local memory and falls back to hwmon `mem_info_vram_total` when unavailable. Fdinfo util/VRAM-used rows are **available** when a matching render node exists. Hwmon xe uses **`temp2_input`** and omits core clock (xe core clock comes from **`intel_xe_gt_clock`** / `tile0/gt*/freq0/act_freq`). No primary blends counters from the other driver family.

**Probe examples (non-exhaustive)**

| Provider family | Probe inputs |
| --- | --- |
| RAPL, coretemp, CPU hwmon | Sysfs nodes exist and are readable (e.g. `energy_uj`, `temp1_input`) |
| Intel GPU hwmon (i915 / xe) | hwmon `name` matches driver; i915 `power1`/`temp1`/GT freq paths; xe `power2`/`temp2`, mem clocks |
| Intel DRM memory (i915 / xe) | Render node accepts the driver memory-region query and reports at least one device-local/VRAM region |
| Intel fdinfo (i915 / xe) | Render nodes for driver; fdinfo util/VRAM keys per BDF under discovery pid |
| Intel xe GT clock | xe render node; readable `device/tile0/gt*/engines/rcs` and `freq0/act_freq` |
| proc | `/proc/stat`, `meminfo`; workload-scoped path probes via discovery **`WorkloadPid`** |
| Vulkan present | Capture recorder IPC listener up (**`BuildLayerEnvironExtra`** non-empty); present delivery still requires presenter PID at activation |

**Coordinator merge of availability**

- **Logical devices** are created by merging **provider devices** with equivalent **`DeviceFingerprint`** (typically same PCI BDF).
- For each **`(catalogId, logical device)`** or device-less **`catalogId`**, the coordinator merges **available** signals from contributing primaries (before **priority** overlap picks the winning provider for export).

**Multi-GPU:** All adapters that pass probing are exposed in **`GetStreamCatalog()`**. **Session** picks one **`LogicalDeviceId`** for the default loadout (heuristic: best coverage of GPU metrics in the loadout; tie-break lower id) and passes that scope on each **`StreamSubscribeRequest`**. **Coordinator activation** enables only bindings whose **`(catalogId, logicalDeviceId)`** pair is subscribed (including derived upstreams on the same scope). CLI/UI remain single-column GPU export; no adapter picker.

### Registry resolve

**`StreamCoordinatorImpl::ResolveRegistry`** runs once per coordinator instance (first catalog access or subscribe), always with the **discovery** **`WorkloadPid`** (PresentMon self). Each game episode builds a fresh coordinator in **`CaptureSessionWorkload::ApplyLoadoutSubscriptions`**; **`CaptureSessionWorkload::Teardown`** / **`ResetForNextGame`** destroy it and call **`PresenterArbiter::Clear()`**. Ordered stages:

1. **Discovery workload PID** — **`MakeDiscoveryWorkloadPid()`** (PresentMon self **`WorkloadPid`**).
2. **Primary ingest** — Each primary **`DiscoverStreamsByDevice(WorkloadPid)`** returns provider devices with **supported** catalog rows; probing marks **available** rows. Only **available** primaries feed the merge (supported-but-unavailable rows are omitted from the activatable registry).
3. **Logical device merge** — Assign **`LogicalDeviceId`** per merged **`DeviceFingerprint`**; record canonical fingerprint per logical device.
4. **Primary materialize** — **Priority** winners among **available** primary rows → **`StreamRegistry`** and provider bindings.
5. **Derived proposals** — Derived providers' **`DiscoverStreamsByDevice(WorkloadPid)`** (second pass) use **`StreamCoordinatorImpl::LogicalDeviceAssignments()`** for GPU fingerprints.
6. **Recursive derived availability** — **`CatalogAvailabilityResolver`** evaluates each derived row against the **primary registry**, with memoized DFS over **`inputCatalogIds`**. **Cycles** log an error and omit the row.
7. **Derived materialize** — **Priority** winners among filtered derived rows; **priority replace** when a derived row collides with an existing registry **`(scope, catalogId)`**.

Activation-time **`ExpandRequiredWithDerivedInputs_`** uses the same cycle guard when walking registered upstream edges.

**Session timing (typical):** presenter lock (when required) → **`RunEpisode`** → **`ApplyLoadoutSubscriptions`** (resolve + subscribe) → segment **`BeginRecording`** when capture opens → **`FinalizeAndWrite`** → **`Teardown`** / **`ResetForNextGame`** on Steam rotation.

#### Spawn vs Steam (coordinator lifetime)

```mermaid
sequenceDiagram
  participant CMD as RunCaptureCommand
  participant SES as CaptureSession
  participant W as CaptureSessionWorkload
  participant Recorder as FrameChannelHandler
  participant Coord as StreamCoordinator
  CMD->>Recorder: StartIpc
  CMD->>SES: spawn supervisor + RunCaptureLoop_
  SES->>Recorder: wait LockedPresenterPid / static pid
  SES->>W: RunEpisode
  W->>Coord: CreateWithCoreProviders + SubscribeToStreams
  W->>Coord: events to segment sinks
  Note over SES,W: Steam: ResetForNextGame destroys Coord between games
```

Reporting uses **`FormatSwapChainAddress`**, catalog-driven frame columns (including DerivedCore **`#present_frame_index`**, **`#present_session_time_ms`** / `TimeInSeconds`, **`#presented_frame_time`** / `msBetweenPresents`, start-to-start per swap chain; Windows classic CSV / Intel API **`PM_METRIC_BETWEEN_PRESENTS`** / **`PM_METRIC_PRESENTED_FRAME_TIME`**), and Windows-compatible units where a 2.3.1 column exists (`GPUMemUsed` / `GPUMemTotalSize` bytes, `CPUFrequency` GHz, `VRAMFrequency` MHz). The first present on each swap chain omits a between-presents interval and is excluded by default; **`--keep-first-frame`** retains it with `NA` in that cell. The summary frame count (**`PresentFrameCount`**) is the CSV data-row count (**`rpt::CountFrameCsvRows`**, sharing the CSV writer's row plan), so the summary and CSV always agree; presents before the recording window are counted in neither. Missing telemetry cells write `NA`, and never-sampled columns are omitted unless **`--all-columns`**. Segment FPS in the text report uses **`PresentFrameCount`** / segment wall seconds from **`SegmentSummary`**.

### Polling

Providers register poll handlers on **`PollScheduler`** at **`ActivateStreamBinding`** per enabled binding. Wake callbacks do not carry session context; **WorkloadPid** / **LogicalDeviceId** come from activate-time binding inside Measurement.

### Provider I/O discipline

Primary providers that read sysfs, `/proc`, or fdinfo follow a fixed lifecycle on the **same provider instance** that runs **`DiscoverStreamsByDevice`** and later **`ActivateStreamBinding`**:

| Phase | Rule |
| --- | --- |
| **DiscoverStreamsByDevice** (target ready) | Run full endpoint discovery and probing once. Store results on the provider (paths, binding maps, fdinfo file lists, max-range metadata). Mark **`available`** from that probe. **Do not** defer the same discovery to the first poll when discover already succeeded. |
| **ActivateStreamBinding** | Open and retain file descriptors (or reusable readers) for every endpoint needed by **active** bindings. Work is proportional to enabled streams only. |
| **DeactivateAllBindings** | Close fds and clear poll baselines ( jiffies, energy deltas, etc.). Discover-time path maps may remain for the same session when **`WorkloadPid`** is unchanged. |
| **Poll** | Read only through cached handles—**no** per-tick `open`, `ifstream`, or **`ReadFileToString`** on hot paths. Re-open only after I/O failure recovery or **`WorkloadPid`** change (fdinfo path lists refresh on PID change only, not on a periodic timer). |
| **Coalescing** | When multiple streams share one source file (e.g. `/proc/meminfo`, one fdinfo gather per PCI BDF), perform **one read per scheduler wake** per provider and share the snapshot across stream callbacks for that wake. |

**Provider I/O reporting:** Every filesystem, syscall, ioctl, IPC, or external API status is checked and has an explicit reporting policy. Expected source absence before any successful observation logs once at debug; surprising initial absence logs once at warn; failure after a source has succeeded logs at error. Repeated failures are suppressed or rate-limited, and recovery clears the broken-state suppression. Providers decide locally whether to continue, retry, disable the source, or use a fallback. Silent failure requires an explicit justification.

**CommonUtilities vs Providers/Common:** generic helpers stay in CommonUtilities; vendor-neutral parse, reusable readers, and **`ProviderPollDefaults.h`** (fast bootstrap poll interval) stay in **Providers/Common**. Vendor-specific gather (Intel RAPL, Intel DRM fdinfo, Intel hwmon sysfs) lives in the corresponding **`pmon_provider_*`** static lib under `Providers/<Name>Provider/`.

**Poll bootstrap:** after **`ActivateStreamBinding`**, **`StreamProviderBase`** may run an **immediate** one-shot poll for direct-read streams or a short **fast-period** sequence (**`kProviderFastPollPeriodNs`**, **`kProviderDeltaBootstrapPollCount`**) for delta-based counters before restoring the session poll period.

### Activation sequence

Registry resolve completes on first catalog/subscribe for a coordinator instance. Subscriptions activate providers on demand.

The diagram below is **direct spawn** (child receives layer env). **`SessionSupervisorLayout::Supervisor`** (`--steam`) reuses the same episode loop with present-based lock and per-game **`ResetForNextGame`**.

```mermaid
sequenceDiagram
  participant SES as CaptureSession
  participant Child as SupervisorOrChild
  participant W as CaptureSessionWorkload
  participant Recorder as FrameChannelHandler
  participant Coord as StreamCoordinator
  participant Sink as IEventSink
  SES->>Child: spawn with layer env
  Child->>Recorder: ContextObserved or first PresentObserved
  SES->>W: RunEpisode after presenter lock
  W->>Coord: CreateWithCoreProviders ResolveRegistry subscribe
  Coord->>Sink: StreamEvent routes
  loop poll or push
    Coord->>Sink: route
  end
```

---

## Stream identification

String ids: `#name` (core) or `namespace#name` (extension). One `#` per id. Overlap on a logical device resolved by **priority**. Core present and correlation ids are declared on provider discovery rows (e.g. **`#present_start_ms`**, **`#present_end_ms`**, **`#time_in_present_ms`**, **`#swapchain_handle`**); **`presentmon list-streams`** prints the merged catalog after probe.

**`StreamId`** is an opaque session stream handle (assigned at resolve). It fully qualifies a resolved stream; deciphering is internal to Measurement.

Use **strong types** for **`LogicalDeviceId`**, **`WorkloadPid`** (internal), **`EventId`**, **`StreamId`**, **`GroupId`** — do not overload one integer for device id, stream handle, and PID.

---

## Logical devices and stream binding

**Provider layer:** GPU catalog entries attach to a **`DeviceFingerprint`** (PCI BDF) on a **provider device**. **`StreamBindingRequirement::LogicalDeviceId`** or **`Both`** declares that the stream is per-adapter at the coordinator boundary. Primaries never emit **`LogicalDeviceId`**.

**Coordinator layer:** Equivalent fingerprints from any primary merge into one **`LogicalDeviceId`**. Competing providers for the same **`catalogId`** on the same logical device resolve by **priority**. Only **available** rows participate in overlap.

**Consumers:** **`GetStreamCatalog().devices`** lists merged adapters. **`StreamSubscribeRequest::logicalDeviceId`** on **`SubscribeToStreams`** selects the adapter for GPU-scoped catalog rows.

**Device-less** streams use a provider device with no fingerprint: machine-wide telemetry, present timing, workload `/proc`, and derived metrics that follow those upstreams. Binding uses **`None`** or **`WorkloadPid`** as declared per stream.

---

## Workload process scope

| Concern | Owner |
| --- | --- |
| Child spawn, layer path, wait/kill launcher | **Session** — **spawn mode:** direct child of `presentmon`; **Steam daemon:** Steam client child, games launched by Steam |
| Layer / IPC env | **Session** — **`vlay::ses::LoaderEnvironmentEdits`**, applied by **`inj::EnvironmentBuilder`** (`VK_LAYER_PATH`, `VK_ADD_LAYER_PATH`, `LD_LIBRARY_PATH`, `VK_INSTANCE_LAYERS`, and optional layer log destination/level/format) plus `PMON_IPC_SOCKET` and `PMON_MODULES` (`present`, plus `overlay` with `--overlay`, `inspection-composed` with boolean `--enable-snapshot` alone, and `inspection` with boolean `--agent-mode`). Agent mode always enables full inspection and pixel capture. |
| Workload-scoped I/O | **Measurement** (**WorkloadPid** from Vulkan recorder; see [Presenter binding](#presenter-binding-spawn-vs-steam-daemon)) |
| Autokill when capture ends | **Session** — **spawn:** optional SIGTERM to **presenting workload** (and/or timed stop on direct child); **Steam daemon:** SIGTERM **presenter** after each game segment when enabled, not Steam |

Session does not inject workload PID into subscribe requests. **Steam supervisor:** **`ResetForNextGame`** clears coordinator and **`PresenterArbiter::Clear()`** between titles.

### Presenter binding (spawn vs Steam daemon)

| Mode | How presenter is latched | Present ingest |
| --- | --- | --- |
| **Direct** (`SessionSupervisorLayout::Direct`, child after `--`) | **`ContextObserved`** on **`vkCreateDevice`** | Presents from connected layer clients while subscriptions are active |
| **Steam supervisor** (`--steam`, **`SetPresentBasedWorkloadLock(true)`**) | First qualifying **`Present`**; comm blocklist skips Steam helper processes | After lock-on, ingest from locked presenter PID |

**`RunCaptureCommand`** calls **`SessionIpcListener::Start`** once; the listener stays up for the whole capture command (including Steam multi-game runs).

---

## Fingerprints and overlap

Each primary emits **provider devices** with structured **`DeviceFingerprint`** (PCI BDF, optional display name). The coordinator **merges** equivalent provider devices into **`LogicalDeviceId`** values. **Availability** for a public metric is merged from primaries’ **available** `(catalogId, provider device)` signals onto `(catalogId, logical device)` (or device-less scope). Overlapping string ids on the same logical device: higher **priority** wins for the export stream. **`DeviceFingerprint`** lives in Measurement **`src/`**; Session sees merge results via **`GetStreamCatalog()`** device sections and **`LogicalDeviceId`** on subscriptions.

---

## Aggregation layer (`pmon_aggregation`)

Implementation: `PresentMon/libs/Aggregation/`.

### Frame correlation

Providers declare **`StreamAggregationBinding`** on each catalog row (`participation` **Frame** vs **Segment**, **essential** vs optional frame fields, **`frameTimeAnchor`**, **`segmentSampleEachEvent`**). Session copies bindings from the resolved catalog into **`FrameRecordCollector`** and **`SegmentSummaryAccumulator`**.

**`FrameRecordCollector`** implements **`IEventSink`**:

1. **Frame** streams with the same non-zero **`GroupId`** fill **`FrameRecord::frameFields`** (one payload per stream id; no overwrite within a group). A row is emitted when every **essential** frame stream for that group has arrived.
2. **`frameAnchorTimeMs`** is taken from the provider-designated anchor stream (Vulkan: **`#present_start_ms`**).
3. **Segment** streams maintain timestamped sample history, retained by age (the incomplete-frame hold timeout plus 1 s of slack, keeping one boundary sample at the cutoff, with a 4096-sample memory cap) so retention does not depend on a stream's poll period; at frame completion the nearest sample to **`frameAnchorTimeMs`** is copied into **`associatedMetrics`**, along with static export seeds.
4. Frame streams with **`segmentSampleEachEvent`** (e.g. **`#time_in_present_ms`**) are rolled up by **`SegmentSummaryAccumulator`**, not duplicated in the collector’s segment latch path.

**Correlated providers (frame claims).** A provider whose samples are not present events does not add fields to
**`IPresentSource`**. For every ingested present, the present provider publishes a **`FrameClaim`** (`Measurement/FrameClaim.h`:
**`FrameKey{pid, surfaceId, serial}`**, **`groupId`**, **`timestampNs`**) on the **`FrameClaimBus`** after it allocates the
group and before it emits the present's own fields. A correlated provider takes the bus from **`ProviderServices::frameClaims`**
in **`BindSession`**, drops its listener in **`UnbindSession`**, and emits its own samples onto the claimed **`groupId`** with an
**`aggb::FrameField`** binding, so they join the same frame row. These are ordinary optional frame fields: they do not change
the present's essential set, and a late optional field opens a new pending entry as any late frame field does. Listeners run
on the ingest thread under the bus lock, so they must not block or add or remove listeners.

**Implemented (current):** ordered frame release with head-of-line blocking: pending groups flush in **`GroupId`** order when the head group satisfies all essential frame streams, or after **`incompleteFrameHoldTimeoutNs`** (default 1500 ms) with a warning. Segment polls can advance the release queue while pending groups exist.

**Potential future directions (not planned, not scheduled, may never ship):**

These are design sketches only. They are not commitments and should not be read as the roadmap.

1. **Release order by present-start or similar timestamp instead of `GroupId`**
   - Today, blocking order follows monotonic **`GroupId`** (Vulkan present ingest allocates one id per present and emits all frame fields on that id in one burst, so id order usually matches ingest order).
   - An alternative would order the pending queue by **`#present_start_ms`** (or **`frameAnchorTimeMs`** once the anchor stream is known), with tie-breakers (e.g. **`GroupId`**, **`EventId`**) when timestamps collide.
   - Motivation: CSV / user-visible chronology aligned with compositor or GPU present time if ingestion or correlation ever reorders relative to allocation order.
   - Cost: head selection needs a sort key that may arrive after other fields; rules required for incomplete heads without anchor values and for out-of-order presents.

2. **Events whose `GroupId` is unknown at first emit**
   - **`FrameRecordCollector`** today ignores frame participation when **`groupId == 0`**; **`GroupId`** is assigned when the provider emits (see [Event model](#event-model)).
   - A future provider or transport might emit measurements before correlation ids exist, or attach **`GroupId`** in a follow-up event.
   - Related idea: an **interposing adapter listener** on **`IEventSink`** that buffers or stages events keyed by **`ActivityId`**, swapchain + frame index, layer message id, or similar until **`GroupId`** (and essentials) are resolved, then re-emits a complete correlated **`StreamEvent`** batch to **`FrameRecordCollector`** (or a dedicated consumer).
   - Requires an explicit staging and merge contract; interacts with release order (group id vs present-start) and with segment vs frame participation.

3. **Single consumer thread with an off-the-shelf MPSC queue**
   - Optional future optimization if profiling shows aggregation mutex contention; not required for correctness today because **`FrameRecordCollector`** serializes with its own mutex.

**Other frame-correlation ideas (still not implemented):** optional grace window after all essentials before finalize so late optional frame fields can arrive; session or catalog overrides for provider essentiality (see comment on **`StreamAggregationBinding.h`**).

### Segment summary

**`SegmentSummaryAccumulator`** observes only streams whose binding has **`segmentSampleEachEvent`**. **`PresentFrameCount`** reads **`SegmentContext::completedFrameCount`** (set at segment finalize from completed frame rows). **`BuildSummary()`** finalizes **`StreamStats::percentiles`** from **`StreamStatsPercentileFractions()`** and fills **`SegmentSummary::byStream`**.

**Frame CSV:** export columns come from **`frameExportCatalog`**; each cell uses **`LookupFrameValue`** (frame fields, then latched **`associatedMetrics`**) and the leaf’s provider-declared **`StreamValueFormat`** (kind, unit, scales, optional **`sessionRelativeTime`**). Duplicate **`csvColumnName`** values are disambiguated with a device suffix when multiple GPUs export the same metric.

### Query engine and active swap chain

**`QueryEngine`** and **`ChainRouter`** live in **`pmon_aggregation`** and serve overlay (and any future recorder consumer that needs sliding-window stream statistics without waiting for segment finalize).

| Type | Role |
| --- | --- |
| **`QueryEngine`** | Ingests **`StreamEvent`** samples into per-stream (and per-chain) series; **`Register`** binds catalog streams to a **`StatSpec`** (a variant with one argument struct per statistic) + **`WindowSpec`**; **`Poll`** returns typed scalars at a monotonic time. |
| **`ChainRouter`** | The single decision of the active swap chain: joins **`#swapchain_handle`** groups to chains, selects the dominant chain over the fixed window N, and logs each change. Records only while a frame-participation query or a lease exists. |

Segment export still uses **`FrameRecordCollector`** and **`SegmentSummaryAccumulator`**; the query engine is an additional sink on the same coordinator events, not a replacement for frame CSV correlation.

### Overlay display data

The overlay **displays** data; it never measures, averages, or computes statistics (design authority: [Overlay data authority](INJECTED_FRAMEWORK_ARCHITECTURE.md#122-overlay-data-authority)). Every value on the panel is produced on this recorder-side path and nowhere else:

```text
Measurement streams -> Aggregation (QueryEngine + ChainRouter)
  -> OverlayRecorder (poll thread) -> Overlay channel (PostQueued series records)
  -> injected framework SeriesStore -> overlay (format and draw only)
```

- **Source streams.** Frame time and FPS derive from the same present-related streams that fill the CSV (**`#presented_frame_time`**, **`#present_start_ms`**, ingested from the layer's raw present records on the Frame channel). GPU/CPU utilization and temperature are the same polled streams that fill the CSV telemetry columns (**`#gpu_util_percent`**, **`#gpu_temp_celsius`**, **`#cpu_util_percent`**, **`#cpu_temp_celsius`**, session GPU scope). Every displayed metric is a catalog stream; no metric exists only for the overlay, and no metric is sourced inside the target process.
- **`QueryEngine` (Aggregation).** An **`IEventSink`** that keeps timestamped samples only for streams read by a registered element, one buffer per stream (and per swap chain for frame-participation streams). Nothing is stored while no registration reads a stream. Callers register **`(stream, stat, window)`** elements once; **`Poll`** evaluates them at a recorder time. Window length, offset, and statistic kind (**mean**, **reciprocal mean** for FPS, **most recent**, and others) are configurable per registration. **EMA** (**`EmaStat`**) is not window based: each stream keeps one running value per (time constant, offset) pair plus a small pending buffer. A sample joins the pending buffer in timestamp order on arrival, and every pending sample at or before `newest - offset` is folded into the running value at that moment, so polls never fold or replay history. **`Poll`** only reads the held value; it does not decay when the stream is silent. A sample older than the newest folded sample is discarded and logged at debug level (rate-limited). The pending buffer is capped at `kMaxSamplesPerSeries` samples per series; beyond that the oldest pending sample is folded early. Only the offset applies to EMA; the window length is ignored. Default overlay poll windows come from **`OverlayRecorderConfig`** (for example 0.5 s length for frame-time readouts). Raw history for each stream is sized to the largest offset plus length among that stream's window elements, so one wide element does not enlarge other streams' buffers. The chain router keeps only the presents of its own window N. The engine does not share the segment-summary accumulator's single end-of-segment rollup path.
- **`ChainRouter` (Aggregation).** The one decision of the **active** swap chain. It consumes **`#swapchain_handle`** events (present timestamp plus handle on each frame **`GroupId`**), joins each group to its chain, and picks the chain with the most presents in the fixed window **`[now - N, now)`** (N = 500 ms by default), ties broken by lowest handle (same rule as Windows **`FrameMetricsSource`** for multi-swapchain games), with no hysteresis. Each change is written to an append-only log, and a time that has been decided keeps its answer, so every reader sees the same chain. The router records only while it has a consumer: a registered query with frame-participation elements, or a lease held by the raw forwarder. **`QueryEngine::Poll`** asks the router for the chain at its poll time, so a query's default window bounds its statistics only. A raw frame-time event is routed by the chain the router had in force at the event's own time, so readouts and the raw graph follow the window the game is actually presenting to. Two other group joins are separate and unchanged: **`FrameRecordCollector`** joins complete frames for the CSV, and **`DerivedCoreStreamProvider`** joins a present to its chain only to compute per-chain present intervals.
- **One interval definition.** Display and export read the same underlying present streams, so the overlay and the CSV cannot disagree about what a frame interval is; the overlay differs by applying a configured windowed statistic on the recorder.
- **`OverlayRecorder` (Session / `pmon_overlay_recorder`).** Owned by **`SessionIpcListener`** when **`--overlay`** is set. Subscribes **`OverlayRecorder::Sink()`** to the loadout streams the panel needs, wires catalog ids into **`QueryEngine`**, and runs a poll thread. Readouts and telemetry are one query polled every **`OverlayRecorderConfig::pollPeriod`**. The average frame-time graph is a second query over the same default window, polled every **`graphPollPeriod`** (10 ms); its element window is `[now - d - L, now - d)`, with grace offset **`frameTimeAverageOffsetNs`** (d, 50 ms) and length **`frameTimeAverageWindowNs`** (L, 150 ms). Each tick: **`Poll`** the registered queries (the chain comes from the router), and forward each raw **`#presented_frame_time`** sample whose group belongs to the chain the router had in force at the event time, into one graph series stamped at event time plus d (so a frame's spike sits on the rising edge of the average box it causes), and publish **`SeriesPoints`** (`OverlayProto.h`) with **`RecorderReactor::PostQueued`**. Every change of the routed chain, including to or from none, clears the raw series through the router's transition listener. On target connect or after a refused post, it resynchronizes with **`OverlayControl`**, **`SeriesSchema`**, and **`SeriesClear`** (all series). The locked presenter pid alone receives targeted control and series traffic.
- **injected framework consumption.** The overlay module registers **`SetRecordHandler`** callbacks on the Overlay channel. The lazy injected framework I/O thread dispatches recorder records in arrival order into **`SeriesStore`** buffers and the control inbox; **`OverlaySession::BeginFrame`** consumes the newest control state. Series packets are **not** tied to present rate: a slow game still receives poll-timed points when the recorder keeps publishing. The UI graph window (milliseconds, currently 5000) only bounds how many points the injected framework retains for plotting; the recorder remains authoritative for metric values and windows.
- **What the overlay may do.** Format a received value to the metric's declared precision and units, retain a bounded time window of received series points exactly as published, derive plot axis bounds from the retained window for drawing only, and apply layout and style. It does not use present timestamps, intervals, or counts to **compute** any displayed metric value.
- **Boundaries.** The injected half of **Overlay** (`OverlayProto`, `OverlayChannelClient`, `OverlaySession`, `SeriesStore`, `module/vulkan`, `module/ui`) includes nothing from Measurement, Aggregation, Session, or Reporting, and the recorder half (`OverlayRecorder*`, `OverlayChannelHandler*`) is never injected. **Aggregation** includes nothing from Overlay. **`OverlayRecorder`** maps engine output onto **`OverlayProto.h`** records; Session does not embed overlay logic outside **`SessionIpcListener`** / workload subscription wiring.

---

## Session layer (`pmon_session`)

Public entry: **`RunCaptureCommand(CaptureSessionConfig)`** (`Commands.h`). Console builds **`CaptureSessionConfig`** from CLI (**`SessionRunOptions`**, **`SessionCaptureOutputOptions`**, **`outNameBase`**).

### Launch modes

| Mode | CLI | Supervisor child | Presenter lock |
| --- | --- | --- | --- |
| **Direct** | `presentmon [opts] -- <child…>` | Spawned workload | Target activation (or toggle: first segment boundary) |
| **Steam supervisor** | `presentmon --steam [opts]` | Long-lived **Steam** client | Present lock-on per game |

**`MeasurementBootstrap`** (used by **`RunCaptureCommand`** and **`RunStreamListCommand`**) builds the default **`SessionLoadout`** from a short-lived catalog coordinator. Each workload episode owns a separate **`StreamCoordinator`** in **`CaptureSessionWorkload`**.

**Steam (`CaptureSession::RunCaptureLoop_`):** wait for presenter → **`RunEpisode`** → write segment artifacts → **`ResetForNextGame`** → repeat until supervisor exit or shutdown. **SIGHUP** ends the active game episode; stale lock-on PID may be ignored once after SIGHUP. Toggle modes use numbered **`_NNN`** file suffixes.

**Direct:** single outer loop; continuous capture validates frame count and child exit in **`RunCaptureLoop_`**. Timing controllers (**`SignalCaptureController`**, **`HotkeyCaptureController`**, **`TimedCaptureController`**) drive segment boundaries via **`ICaptureControllable`**.

### Per-episode capture objects

| Type | Role |
| --- | --- |
| **`CaptureSessionWorkload`** | **`ApplyLoadoutSubscriptions`**, static queries, **`RunEpisode`**, **`Teardown`** / **`ResetForNextGame`** |
| **`CaptureSessionSegment`** | Owns **`FrameRecordCollector`** and **`SegmentSummaryAccumulator`**; coordinator delivers events to each collector directly; segment handles **`BeginRecording`** / **`EndRecording`** and **`FinalizeAndWrite`** |
| **`SessionActivation`** | **`DefaultSessionLoadout`**, **`PickSessionGpu`**, **`AppendSubscriptionsFromLoadout`**, export catalog helpers |

Loadout GPU scope: **`SessionLoadout::Entry::logicalDeviceId`** after **`PickSessionGpu`**. **`CaptureSessionWorkload::SessionGpuDisplayName()`** resolves **`#gpu_device_name`** or catalog device name for CSV metadata.

---

## Reporting layer (`pmon_reporting`)

Segment finalize (**`CaptureSessionSegment::FinalizeAndWrite`**) builds **`CaptureSegmentFramePackage`** and **`agg::SegmentSummary`**, then:

- **`WriteCaptureSegmentFrameCsv`** → `<outname>_frames.csv` (numbered suffix when toggle segments pass **`segmentIndex`**; Steam may rewrite **`outNameBase`** per locked app).
- **`WriteCaptureSegmentSummary`** → **`FormatSessionReport`** to **stdout**; optional **`<outname>_summary.txt`** when **`SessionCaptureOutputOptions::writeSummary`** (`--summary`).

**`FormatFrameCsv`** / **`WriteFrameCsv`** accept **`rpt::CaptureSegmentFramePackage`**. **`FormatSessionReport`** accepts **`agg::SegmentSummary`**. Telemetry columns follow **`frameExportCatalog`**; cell lookup via **`LookupFrameValue(frame, streamId)`** (numeric metrics still expose **`LookupFrameMetric`** as a double view).

**`TelemetrySummaryCsvWriter`** formats **`SegmentSummary::byStream`** with row names from **`catalogByStreamId`** (library API; not CLI-wired).

---

## PollScheduler

Owned by **`StreamCoordinator`**, background thread. Providers register poll handlers at activation. Optional per-stream period overrides use **`StreamSubscribeRequest::pollPeriodNs`** on the loadout entries.

---

## Provider packaging

### Static registration and assembly

Bundled providers are **static libraries**, not runtime `.so` plugins. Each provider `.cpp` registers at **dynamic static initialization** (before **`main`**) by calling **`RegisterPrimaryStreamProvider`** or **`RegisterDerivedStreamProvider`**, which append factory callables to the singleton **`ProviderFactoryRegistry`** in **`Measurement/src/`**. **`StreamCoordinator::CreateWithCoreProviders()`** calls **`CreateCoreStreamProviders`** (**`RegisterCoreProviders.cpp`**) to instantiate primaries (by priority) then derived providers from that list.

The link target **`pmon_msr_registered`** pulls **`pmon_msr_core`** and every bundled provider library with **`WHOLE_ARCHIVE`** so the linker retains translation units whose only “use” is static registration. Without whole-archive, factories never run and the registry stays empty.

**`Providers/Common`** holds code **multiple providers** need when **authoring** a plugin (bases, parse helpers, poll I/O). The factory registry is **not** Common—it is coordinator infrastructure in **`src/`** because only core reads the sorted registration list.

### Vulkan layer packaging

One loader layer (**`VK_LAYER_PMON_present`**, `libpmon_vulkan_layer.so`) hosts independent **features** on a feature-neutral core:

- **`VulkanLayerCore`** (`InjectedFramework/vulkan/`, `pmon_vulkan_layer_core`): dispatch, device/queue/swapchain contexts, and **`AdapterRegistry`**. Before/creation hooks run in registration order, after/teardown hooks in reverse; each call is exception-guarded. **`PresentContext`** lets a feature replace the present wait semaphores; the core brackets **only the downstream** `vkQueuePresentKHR` with timestamps.
- **Present measurement** (`pmon_injected_module_present_vulkan`, **`msr::present::vk::VulkanPresentAdapter`** in **`PresentProvider/module/vulkan/`**): emits API-neutral `ContextObserved`, `SurfaceObserved`, `SurfaceDestroyed`, and `PresentObserved` records over the **Frame channel** through the layer's **`ipc::ClientRuntime`** (**`PMON_IPC_SOCKET`**). Always installed.
- **Overlay** (`overlay` injected framework module: the API-neutral **`ovl::OverlaySession`** owns the `pmon_ui` store, **`SeriesStore`**, and components; it is display-only and neither measures nor aggregates any value; **`ovl::vk::VulkanOverlayAdapter`** in `pmon_injected_module_overlay_vulkan` renders them): connects the Overlay channel at module install, registers record handlers for **Control** and **series** records (`0x0505` **`SeriesSchema`**, `0x0506` **`SeriesPoints`**, `0x0507` **`SeriesClear`**), and draws the ImGui panel in **`MutatePresentAugment`** (one submit waiting on the application's semaphores; the present then waits on the overlay's semaphore), or into the inspection module's offscreen target through **`MutatePresentRenderAugmentation`** for an overlay-only capture. Recorder-to-framework overlay traffic uses **`PostQueued`** datagrams processed on the injected framework I/O thread independently of presents. With no recorder data the panel shows `NA` or stays hidden; there is no standalone mode. Composed only when **`PMON_MODULES`** names `overlay` (set by **`presentmon --overlay`**). Only the recorder's locked target draws: the recorder sends **Control** with `targeted=1` to that pid (and `targeted=0` to a previous target), and the feature builds its GPU resources on the first targeted present, so other processes loading the layer pay only the swapchain usage flag.
- **`pmon_vulkan_layer`**: **`LayerShim.cpp`** + **`InjectedModuleComposition.cpp`** in **`shared/VulkanLayer/`** — the only code that knows both features. Measurement registers first, so its **`After<vkQueuePresentKHR>`** observer runs last and overlay work never sits inside the measured interval.
- **`Ipc/`** (`pmon_ipc`): the shared transport. The layer holds one leaked **`ClientRuntime`** (lazy per-channel connect, fork-aware, never blocks a present); the recorder runs one **`RecorderReactor`** (Asio I/O thread, handshake with build identity, per-connection stats).
- **`PresentProvider/`** (`pmon_provider_present`): **`FrameChannelHandler`** (recorder side of the Frame channel), **`PresenterArbiter`** (lock policy), **`PresentRecorderProvider`** (catalog, static **`#workload_pid`**, present ingest via **`BindPresentSource`**).
- **`StreamCoordinator::CreateWithCoreProviders`**: binds the **`IPresentSource`** to the present provider.
- **Session overlay wiring**: **`SessionIpcListener`** constructs **`ovl::OverlayRecorder`** with **`--overlay`** and registers its channel handler on the shared reactor; **`CaptureSessionWorkload`** subscribes **`OverlayRecorder::Sink()`** alongside segment collectors, resolves stream ids from the loadout, and calls **`SetPresenterPid`** when the presenter locks. See [Overlay display data](#overlay-display-data).

**Separation rules** (enforced by **`scripts/check-lib-include-boundaries.sh`**): the injected half of **Overlay** includes nothing from Measurement, Aggregation, Session, or Reporting, and the recorder half is never included from injected code; **Measurement** includes nothing from Overlay, and recorder Measurement (everything outside **`PresentProvider/module/vulkan/`**, the injected Vulkan adapter) includes nothing from VulkanLayerCore; **VulkanLayerCore** includes neither feature nor **Ipc**; **Session** includes no layer core and reaches Vulkan only through the host-linked **`pmon_vulkan_session`** target (**`InjectedFramework/vulkan/session/`**, std-only); **Ipc** includes no feature, no spdlog, and no nlohmann/json. Both channels share only **`pmon_ipc`**.

```text
PresentMon/libs/Ipc/include/Ipc/
PresentMon/libs/Measurement/include/Measurement/
PresentMon/libs/Measurement/src/
PresentMon/libs/Measurement/Providers/*/src/
PresentMon/libs/Aggregation/include/Aggregation/
PresentMon/libs/Session/include/Session/
PresentMon/libs/Reporting/include/Reporting/
PresentMon/libs/InjectedFramework/vulkan/include/VulkanLayerCore/
PresentMon/libs/Overlay/include/
PresentMon/libs/Overlay/src/
PresentMon/libs/Overlay/module/ui/include/Ui/
PresentMon/libs/Overlay/module/vulkan/
PresentMon/apps/Console/src/
PresentMon/shared/VulkanLayer/
```

---

## Inspection overhead (measured)

Presentbench2 A/B on Wayland (`--vk-mode mailbox --frame-sleep 0 --duration-s 20`,
three repetitions per row, presentmon CSV medians). Columns: the build before
the composed-only change (full `inspection` with `--enable-snapshot`) against
the build after it (`inspection-composed` for snapshot-only):

| Case | p99 `msBetweenPresents` before | p99 after | `TimeInPresentMs` before | after |
| --- | --- | --- | --- | --- |
| no inspection | 0.386 ms | 0.388 ms | 0.0230 ms | 0.0226 ms |
| `--enable-snapshot`, idle | 0.386 ms | 0.385 ms | 0.0232 ms | 0.0227 ms |
| `--enable-snapshot`, one `snapshot` | 0.390 ms | 0.386 ms | 0.0232 ms | 0.0228 ms |

The worst frame in the snapshot window ranged 2.4 to 4.6 ms before and 2.3 to
5.6 ms after. Composed-only mode leaves the idle overhead unchanged within
noise, and it did not measurably reduce the snapshot-time hitch. The hitch
range is unchanged, so the hook-subscription changes are not its cause or cure.
Treat this as "no regression" evidence, not as a speedup.

## Session time base

**CLOCK_MONOTONIC**; CSV relative times use **`SessionResult::sessionStartNs`**.

---

## Out of scope (current product)

- Dynamic `.so` provider plugins
- Mandatory root/debugfs for core export
- Generic multi-producer IPC beyond Vulkan present transport
- Full README column catalog in this document

# Measurement and metrics architecture

Design authority for PresentMon-Linux: observation, device correlation, aggregation, session orchestration, and export. Maps to `PresentMon/libs/` and each module’s public headers under `include/<Module>/`.

Registry resolve runs on the **per-workload** `StreamCoordinator` at first **`GetStreamCatalog()`** / **`SubscribeToStreams`** using PresentMon’s own **`WorkloadPid`** for discovery probes. Primaries mark **`ProviderStreamCatalogEntry::available`**; only available rows get **`streamId`** in the merged catalog. **`CaptureSessionWorkload::ApplyLoadoutSubscriptions`** (start of **`RunEpisode`**) subscribes the loadout to **`FrameRecordCollector`** and **`SegmentSummaryAccumulator`** after presenter lock when required. Frame rows are gated with **`CaptureSessionSegment::BeginRecording`** / **`EndRecording`** (**`FrameRecordCollector::SetFrameRecordingEnabled`**). Locked presenter PID comes from **`VulkanCaptureHost`**; static **`#workload_pid`** follows activation.

---

## Purpose

PresentMon-Linux collects time-stamped **stream events** (mostly **measurements**) during a recording session and exports:

- **Per-frame CSV** (`<outname>_frames.csv`) on every successful capture
- **Session text report** on stdout; optional `<outname>_summary.txt` with `--summary`

Capture is driven by a **Vulkan loader layer** in the target game process (present IPC to the host provider in `presentmon`). Session can **spawn a child** with layer environment variables (standalone benchmarks, explicit Steam wrapper chains) or run **Steam daemon mode** (`--steam`): launch the Steam client with the same layer env and wait for games started from Steam (UI or `steam -applaunch`). See [Session launch modes](#session-launch-modes).

There is no separate fixed-interval telemetry CSV. Observations use one **`StreamEvent`** model on **`IEventSink`**; aggregation and reporting consume events and derived frame artifacts, not parallel telemetry struct pipelines.

### Design goals

1. **Registry at coordinator creation** — String catalog ids; **endpoint probe** at resolve using PresentMon’s own **`WorkloadPid`** for path availability; **`StreamId`** stable for that coordinator instance. Session destroys the coordinator between Steam game episodes; capture host owns presenter lock.
2. **Supported vs available** — Each primary reports metrics it **supports** and, after best-effort probing, which are **available** per **provider device**. The coordinator merges availability for consumers; only **available** streams enter the activatable registry (**`streamId`** on catalog leaves). **`GetStreamCatalog()`** also lists unavailable primaries with **no `streamId`**.
3. **Unified events** — Push and polled sources share **`StreamEvent`** (timestamp, optional **`StreamPayload`** payload, and ids; see [Event model](#event-model)). Non-measurement stream events (e.g. future association/control) may use the same envelope without a scalar sample.
4. **Single scalar per event** — No wide fixed sample structs in the product path; aggregation uses **maps keyed by catalog id** where needed.
5. **Provider-owned semantics** — Primaries own I/O, counter math, and **provider device** definitions; they do not use **`LogicalDeviceId`**. Cross-stream derived metrics live in **`Providers/DerivedCore`** only.
6. **Logical devices from merge** — **`LogicalDeviceId`** values are assigned by the coordinator when merging **provider devices** (equivalence on **`DeviceFingerprint`**, typically PCI BDF). Overlap by **priority** on the same adapter. System, present, and workload streams are device-less.
7. **Per-measurement rates** — **`PollScheduler`**; no requirement to bundle measurements into one tick struct.
8. **Activation on demand** — Coordinator enables streams from **`SubscribeToStreams`** (after registry resolve); derived upstreams activate inside the coordinator when outputs are subscribed.
9. **Public vs private** — **Metrics** are public measurements exported via aggregation/reporting; private ids are derived inputs only. **Sibling libs** see only each module’s `include/<Module>/` tree (see [Header visibility](#header-visibility-and-cmake-include-discipline)).
10. **Session orchestration** — **`PresentMon/libs/Session/`** owns process launch (spawn child or Steam daemon), layer/loadout wiring, and capture timing; Measurement owns semantics, discovery, and routing. **Multi-GPU:** Measurement exposes all adapters providers discover; Session **selects one logical GPU** for telemetry (opaque to CLI/UI) and subscribes with that **`LogicalDeviceId`**; coordinator **activates only subscribed `(catalogId, logicalDeviceId)` bindings**.

---

## Library layout

| Directory | CMake target | API namespace | Role |
| --- | --- | --- | --- |
| `PresentMon/libs/Measurement/` | `pmon_msr_core`, `pmon_provider_*` | `pmon::lin::msr` | Coordinator, registry, PollScheduler, providers |
| `PresentMon/libs/Aggregation/` | `pmon_aggregation` | `pmon::lin::agg` | **`FrameRecordCollector`**, **`FrameRecord`**, **`SegmentSummary`**, **`SegmentSummaryAccumulator`** |
| `PresentMon/libs/Session/` | `pmon_session` | `pmon::lin::ses` | **`RunCaptureCommand`**, **`CaptureSession`**, **`CaptureSessionWorkload`**, **`SessionActivation`**, supervisor spawn, timing controllers |
| `PresentMon/libs/Reporting/` | `pmon_reporting` | `pmon::lin::rpt` | Segment frame CSV, segment summary (stdout + optional file), **`TelemetrySummaryCsvWriter`** (library-only) |
| `PresentMon/libs/VulkanLayerHost/` | `pmon_vulkan_layer_host` | `pmon::lin::vkp` | Present IPC wire types, **`VulkanCaptureHost`** |
| `PresentMon/apps/Console/` | `presentmon` | `pmon::lin::cli` (options) | CLI → **`CaptureSessionConfig`** / **`RunCaptureCommand`** |
| `PresentMon/shared/` | `pmon_vulkan_layer` (SHARED) | — | Loader **`LayerShim.cpp`** + layer manifest |

**CommonUtilities** (`pmon_common_utilities`) provides logging, clocks, generic file/string helpers, generic process/group checks, and the reusable CLI framework. It does **not** host measurement endpoint discovery, sysfs node semantics, or catalog-specific permission copy.

**Providers/Common** (`pmon_provider_common`, namespace `pmon::lin::pcom`) holds **vendor-neutral** shared code: proc/meminfo/fdinfo token **Parse**, and **ReusableTextFile** for poll I/O. Intel-specific sysfs/fdinfo gather and RAPL permission hints live in **`pmon_provider_intel_rapl`** and **`pmon_provider_intel_fdinfo`** beside their primaries. RAPL permission guidance is logged at provider discovery (`LogIntelRaplPermissionHintOnce`); only code under **`IntelRaplProvider/`** may include **`IntelRaplPermission.h`**.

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

That tree is intentionally minimal (six headers); everything else under Measurement—including **`StreamRegistry`**, **`IStreamProvider`** / stream provider bases, IPC transport, and **`StreamEventIds`**—is **`pmon_msr_internal`** only. Runtime catalog strings: **`presentmon list-streams`**.

Vulkan present **SEQPACKET IPC** wire types live in **`VulkanLayerHost/VulkanCaptureIpc.h`**; the layer `.so` and **`VulkanCaptureHost`** ( **`VulkanLayerHost/`** ) consume them. Session uses **`VulkanCaptureHost::BuildLayerEnvironExtra`** only.

Coordinator implementation (**`StreamCoordinatorImpl`**), **`ProviderFactoryRegistry`**, provider bases under **`Providers/Common`**, **`PollScheduler`**, and gather/parse helpers are also on **`pmon_msr_internal`** (see above). **`Measurement/src/`** owns coordinator glue (including the factory registry and **`CreateCoreStreamProviders`**). **`Providers/Common`** is for shared **provider authoring** only—not coordinator singletons like the factory registry (exception: **`StreamCoordinatorImpl`** still includes the Vulkan present host concretely; see [Vulkan present host](#vulkan-present-host-intentional-special-case)).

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
| **Aggregation** | Correlate presents into **`FrameRecord`**; **hold-last-value** telemetry into **`associatedMetrics`**; **`SegmentSummaryAccumulator`** builds **`SegmentSummary`** (`StreamStats` per **`StreamId`**) |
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

Session does not replace coordinator routing; **`AppendSubscriptionsFromLoadout`** batches **`SubscribeToStreams`** for the loadout and runs the chosen [launch mode](#session-launch-modes).

### Planned extensions (not implemented)

- Trace record/playback between primaries and coordinator
- Windowed aggregation (percentiles, thresholds, delayed windows)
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
    Vk[VulkanLayerProvider]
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
| **Target ready** | For **discovery**, PresentMon’s own PID probes path availability at **`ResolveRegistry`**. For **activation** and workload-scoped static reads, the locked presenter **`WorkloadPid`** from **`VulkanCaptureHost`** when set. |
| **Resolved stream** | A registry row with session-stable **`StreamId`**, **`catalogId`**, optional **`LogicalDeviceId`**, after post-ready resolve. |
| **Available stream** | A resolved stream whose primary (or derived chain) passed availability; listed by **`GetStreamCatalog()`**. |

**WorkloadPid** is discovered inside Measurement from Vulkan layer IPC, not passed from Session on subscribe. **Spawn mode:** **`TargetActivation`** on **`vkCreateDevice`** sets the presenter PID when the layer connects to the session socket. **Steam daemon mode:** the host ignores activation for lock-on; the first qualifying **`Present`** IPC message sets **`WorkloadPid`** (see [Presenter binding](#presenter-binding-spawn-vs-steam-daemon)). Session tracks the **direct child** PID (spawn target or Steam client) and uses layer-reported **workload PID** for proc/fdinfo scope and autokill—not via a public coordinator “presenter PID” API.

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
  timestampNs : TimestampNs   // CLOCK_MONOTONIC; 0 when a provider has no sample time (e.g. #swapchain_handle)
  value       : StreamPayload (double | uint64 | uint32 | int32 | string)
}
```

For **measurement** streams, **`value`** holds the sample. Future **non-measurement** **`StreamEvent`** kinds may ignore or reinterpret **`value`**; association-style events are expected to use ids on the envelope rather than a parallel event type.

**`IEventSink::OnEvent(const StreamEvent&)`** is the only subscriber callback. Every catalog stream emits the same shape: providers set **`timestampNs`** from the sample clock (poll time or present IPC time). The Vulkan present path emits **`#swapchain_handle`** on the same **`GroupId`** as present timing with **`timestampNs`** zero and a **`uint64`** handle in **`value`**, so Aggregation can attach **`FrameRecord::swapchainHandle`** without a separate annotation event type. **`#present_start_ms`** and **`#present_end_ms`** share a non-zero **`ActivityId`** allocated at emit time so interleaved start/end events pair unambiguously; other streams leave **`activityId`** at **0**.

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
| **`CreateWithCoreProviders(VulkanCaptureHost*)`** | Core providers + PollScheduler; binds capture host to Vulkan present provider; registry resolve runs immediately after wiring |
| **`GetStreamCatalog()`** | **`StreamCatalog`**: **`global`** leaves plus **`devices[]`** (**`CatalogStreamEntry`**: **`catalogId`**, **`delivery`**, optional **`streamId`** when resolved/sampleable). Unavailable primaries have **no `streamId`**. |
| **`SubscribeToStreams(span<StreamSubscribeRequest>, IEventSink&)`** | Batch subscribe then **one** activation pass (Session loadout). Each request carries catalog id, optional device scope, optional poll period. Subscriptions live until the coordinator is destroyed. |

**`VulkanCaptureHost`** (Session-owned): IPC listener, Steam attach / presenter lock, **`BuildLayerEnvironExtra`**, ingest dispatch to the Vulkan present provider.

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
| Vulkan present | Capture host IPC listener up (**`BuildLayerEnvironExtra`** non-empty); present delivery still requires presenter PID at activation |

**Coordinator merge of availability**

- **Logical devices** are created by merging **provider devices** with equivalent **`DeviceFingerprint`** (typically same PCI BDF).
- For each **`(catalogId, logical device)`** or device-less **`catalogId`**, the coordinator merges **available** signals from contributing primaries (before **priority** overlap picks the winning provider for export).

**Multi-GPU:** All adapters that pass probing are exposed in **`GetStreamCatalog()`**. **Session** picks one **`LogicalDeviceId`** for the default loadout (heuristic: best coverage of GPU metrics in the loadout; tie-break lower id) and passes that scope on each **`StreamSubscribeRequest`**. **Coordinator activation** enables only bindings whose **`(catalogId, logicalDeviceId)`** pair is subscribed (including derived upstreams on the same scope). CLI/UI remain single-column GPU export; no adapter picker.

### Registry resolve

**`StreamCoordinatorImpl::ResolveRegistry`** runs once per coordinator instance (first catalog access or subscribe), always with the **discovery** **`WorkloadPid`** (PresentMon self). Each game episode builds a fresh coordinator in **`CaptureSessionWorkload::ApplyLoadoutSubscriptions`**; **`CaptureSessionWorkload::Teardown`** / **`ResetForNextGame`** destroy it and call **`VulkanCaptureHost::ClearWorkloadLock()`**. Ordered stages:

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
  participant Host as VulkanCaptureHost
  participant Coord as StreamCoordinator
  CMD->>Host: StartIpc
  CMD->>SES: spawn supervisor + RunCaptureLoop_
  SES->>Host: wait LockedPresenterPid / static pid
  SES->>W: RunEpisode
  W->>Coord: CreateWithCoreProviders + SubscribeToStreams
  W->>Coord: events to segment sinks
  Note over SES,W: Steam: ResetForNextGame destroys Coord between games
```

Reporting uses **`FormatSwapChainAddress`**, catalog-driven frame columns (including DerivedCore **`#present_frame_index`**, **`#present_session_time_ms`** / `TimeInSeconds`, **`#presented_frame_time`** / `msBetweenPresents`, start-to-start per swap chain; Windows classic CSV / Intel API **`PM_METRIC_BETWEEN_PRESENTS`** / **`PM_METRIC_PRESENTED_FRAME_TIME`**), and Windows-compatible units where a 2.3.1 column exists (`GPUMemUsed` / `GPUMemTotalSize` bytes, `CPUFrequency` GHz, `VRAMFrequency` MHz). The first present on each swap chain omits a between-presents interval and is excluded by default; **`--keep-first-frame`** retains it with `NA` in that cell. Missing telemetry cells write `NA`, and never-sampled columns are omitted unless **`--all-columns`**. Segment FPS in the text report uses **`PresentFrameCount`** / segment wall seconds from **`SegmentSummary`**.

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
  participant Host as VulkanCaptureHost
  participant Coord as StreamCoordinator
  participant Sink as IEventSink
  SES->>Child: spawn with layer env
  Child->>Host: target activation or present lock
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
| Layer / IPC env | **Session** — **`VulkanCaptureHost::BuildLayerEnvironExtra`** (`VK_LAYER_PATH`, `VK_ADD_LAYER_PATH`, `LD_LIBRARY_PATH`, `VK_INSTANCE_LAYERS`, `PMON_EVENT_SOCKET`, `PMON=1`, optional layer log env) |
| Workload-scoped I/O | **Measurement** (**WorkloadPid** from Vulkan host; see [Presenter binding](#presenter-binding-spawn-vs-steam-daemon)) |
| Autokill when capture ends | **Session** — **spawn:** optional SIGTERM to **presenting workload** (and/or timed stop on direct child); **Steam daemon:** SIGTERM **presenter** after each game segment when enabled, not Steam |

Session does not inject workload PID into subscribe requests. **Steam supervisor:** **`ResetForNextGame`** clears coordinator and **`VulkanCaptureHost::ClearWorkloadLock()`** between titles.

### Presenter binding (spawn vs Steam daemon)

| Mode | How presenter is latched | Present ingest |
| --- | --- | --- |
| **Direct** (`SessionSupervisorLayout::Direct`, child after `--`) | **`TargetActivation`** IPC on **`vkCreateDevice`** | Presents from connected layer clients while subscriptions are active |
| **Steam supervisor** (`--steam`, **`SetPresentBasedWorkloadLock(true)`**) | First qualifying **`Present`**; comm blocklist skips Steam helper processes | After lock-on, ingest from locked presenter PID |

**`RunCaptureCommand`** calls **`VulkanCaptureHost::StartIpc`** once; the listener stays up for the whole capture command (including Steam multi-game runs).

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
3. **Segment** streams maintain timestamped sample history; at frame completion the nearest sample to **`frameAnchorTimeMs`** is copied into **`associatedMetrics`**, along with static export seeds.
4. Frame streams with **`segmentSampleEachEvent`** (e.g. **`#time_in_present_ms`**) are rolled up by **`SegmentSummaryAccumulator`**, not duplicated in the collector’s segment latch path.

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

### Vulkan present packaging

- **`VulkanLayerHost/`** (`pmon_vulkan_layer_host`): **`VulkanCaptureIpc.h`**, **`VulkanEventTransport`**, **`VulkanCaptureHost`**.
- **`VulkanPresentHostProvider`**: catalog, static **`#workload_pid`**, present ingest via **`BindCaptureHost`**.
- **`pmon_vulkan_layer`**: **`LayerShim.cpp`** in **`shared/MeasurementVulkanLayer/`** (links **`pmon_provider_vulkan_present`** + **`pmon_msr_internal`**).
- **`StreamCoordinator::CreateWithCoreProviders`**: binds capture host to the Vulkan provider.

```text
PresentMon/libs/VulkanLayerHost/include/VulkanLayerHost/
PresentMon/libs/Measurement/include/Measurement/
PresentMon/libs/Measurement/src/
PresentMon/libs/Measurement/Providers/*/src/
PresentMon/libs/Aggregation/include/Aggregation/
PresentMon/libs/Session/include/Session/
PresentMon/libs/Reporting/include/Reporting/
PresentMon/apps/Console/src/
PresentMon/shared/MeasurementVulkanLayer/
```

---

## Session time base

**CLOCK_MONOTONIC**; CSV relative times use **`SessionResult::sessionStartNs`**.

---

## Out of scope (current product)

- Dynamic `.so` provider plugins
- Windowed metric aggregation service
- Mandatory root/debugfs for core export
- Generic multi-producer IPC beyond Vulkan present transport
- Full README column catalog in this document

# LLM and test accessibility and integration

Status: Implemented snapshot path; Test Engine remains deferred

This document defines how PresentMon exposes UI, graphics, metrics, IPC, logs,
and automation to LLM agents and test systems. It is a companion to the
[Injected framework architecture](INJECTED_FRAMEWORK_ARCHITECTURE.md).

The implementation has two primary goals:

1. Make one rendered present directly verifiable through structured text,
   metrics, and correlated images.
2. Keep UI state deterministic and leave a stable seam for a future ImGui Test
   Engine integration.

Agent accessibility is designed into product boundaries. Capture health remains
in recorder and layer JSONL logs rather than in the snapshot protocol.

---

## 1. Architectural principles

1. **Recorder-mediated access** - LLM-facing interfaces terminate in `presentmon`.
   A injected framework never exposes a public remote control endpoint.
2. **One UI source of truth** - Mutable UI state (overlay visibility) lives in
   a single store, not in individual widgets.
3. **Retained PresentMon components, immediate ImGui backend** - PresentMon UI
   is a retained component tree rendered through ImGui.
4. **Semantic identity** - Every user-visible component has a stable ID,
   role, and label.
5. **ImGui Test Engine first** - UI input simulation and scripted automation
   use the existing ImGui test system. PresentMon wrappers augment it rather
   than replace it.
6. **Correlated evidence** - UI dumps, metrics, and pixels carry common
   snapshot, surface, present, and state-generation identities.
7. **Bounded and optional** - The snapshot path is enabled only by boolean
   `--enable-snapshot` (or `--agent-mode`) and cannot create unbounded queues, images, or graph
   histories.
8. **No graphics work on agent or IPC threads** - Requests become bounded
   intents consumed at declared safe graphics or UI hooks.

---

## 2. System boundary

The agent-facing path is:

```text
injected framework inspection providers and UI components
    -> Inspection channel on the capture listener
    -> presentmon snapshot service on a separate same-user listener
    -> composed PNG (snapshot) or pmon.dump JSON and PNG bundle (dump)
    -> LLM or test runner
```

Internal recorder/injected framework communication uses the injected framework architecture's Asio transport and
cereal records. Agent-facing formats are stable textual documents and image
files. Agents do not need to understand cereal, native graphics handles, or injected framework
module implementation details.

Boolean `--enable-snapshot` enables the Inspection channel and composed-image
capture before swapchain creation; it serves `snapshot` only. Boolean
`--agent-mode` enables all agent facilities (the `dump` command and every
section) and implies `--enable-snapshot`. Agent access is read-only: `snapshot`
and `dump`.

---

## 3. Retained UI component framework

PresentMon wraps product ImGui calls in retained components. The component tree
is the authority for UI structure and semantic identity; ImGui remains the
rendering and input backend.

```cpp
class IUiComponent
{
public:
	virtual ~IUiComponent() = default;
	[[nodiscard]] virtual const std::string& Id() const = 0;
	// Renders through the frame's backend and records semantic nodes.
	virtual void Render(UiFrame& frame) const = 0;
};
```

Components own:

- stable identity and hierarchy
- component role and human-readable label
- layout and style properties
- rendering behavior
- semantic inspection metadata
- ImGui Test Engine item metadata

Components do not own independently mutable application state. Mutable values
come from the UI store or from bounded data sources referenced by the store.

The initial component library should include:

- panel
- text
- metric readout and plot
- conditional content
- a constrained custom-component escape hatch

Direct product ImGui calls are confined to component renderers and backend
adapters. Include-boundary checks should prevent feature and product code from
bypassing the framework. A custom component must still declare its semantic
node, stable ID, and inspection behavior.

---

## 4. UI store

A small typed C++ store is the single source of truth for UI state. The only
mutable state is overlay visibility; the theme, the metric set, and the graph
window are fixed by the product.

```cpp
class UiStore
{
public:
	bool SetVisible(bool visible);
	[[nodiscard]] UiStateSnapshot Snapshot() const;
	[[nodiscard]] uint64_t Generation() const;
};
```

`SetVisible` commits one new generation when the value changes and commits
nothing otherwise. No consumer observes a partially applied change. Visibility
is set only from recorder-generated overlay control; the remote control snapshot endpoint
never changes UI state.

### 4.1 Cross-process authority

`presentmon` is authoritative for persistent configuration, target selection,
and recorder control. A injected framework store is a versioned local replica plus transient
render state.

- Recorder updates arrive as complete generated control state.
- The injected framework applies recorder visibility updates through `UiStore::SetVisible`.
- The recorder publishes the resulting authoritative generation.

The initial input-less overlay primarily uses recorder-to-framework state replication.

Metric values follow the same authority rule. The recorder measures, averages, and
otherwise processes every metric the overlay shows, and the injected framework store and
buffers only hold what the recorder sent. Nothing in an injected framework store, component, or
inspection section measures or derives a metric value (see
[Overlay data authority](INJECTED_FRAMEWORK_ARCHITECTURE.md#122-overlay-data-authority)).

### 4.2 Style

Components use semantic style tokens resolved by one fixed style sheet.
Product code does not scatter direct ImGui style operations.

---

## 5. Deterministic frame processing

One UI frame follows this order:

1. Consume the newest control inbox state (`BeginFrame`).
2. Apply pending recorder visibility control to the store.
3. Take one immutable state snapshot (store + `SeriesStore` frame).
4. Render the retained component tree through the ImGui backend.
5. Record semantic nodes and ImGui Test Engine metadata.
6. Publish the completed semantic tree and store generation.

The injected framework I/O thread validates incoming records and invokes module
**`SetRecordHandler`** callbacks. Overlay handlers append series points into
`SeriesStore` and deposit control inbox state. They never render UI, mutate
the store on the graphics thread, or call a graphics API.

---

## 6. Semantic UI inspection

The semantic tree is a direct projection of:

```text
retained component definition
+ immutable state snapshot
+ rendered ImGui bounds and status
```

Each semantic node can expose:

- component ID and parent
- role and label
- value and units
- resolved style tokens
- bounds
- visible, enabled, focused, hovered, and active state
- store generation
- surface ID and present serial

The runtime retains the latest complete tree and, when tracing is enabled, a
bounded history.

`presentmon dump --ui-tree --outname <name>` emits
the authoritative `ui-tree.json` (JSON only; there is no text rendering). Each
node reads like this summary:

```text
window overlay.main "PresentMon" visible
  readout overlay.fps "FPS" = 144.2 fps
  readout overlay.gpu_util "GPU utilization" = 81.4 %
  plot overlay.frame_time window_ms=5000 points=142 axis=5.0..10.0 ms
```

A readout or plot node reports only recorder-supplied data: the latest received
value (or `NA`), the graph window in milliseconds, the number of retained
points, and axis bounds used for drawing. A node never reports a statistic
computed by the overlay.

The retained component tree replaces a passive shadow tree inferred from raw
ImGui calls. Draw lists are never treated as semantic UI.

---

## 7. ImGui Test Engine

The ImGui Test Engine is the primary UI automation mechanism for:

- item discovery and interaction
- pointer and keyboard input simulation
- focus and navigation
- clipping and visibility behavior
- screenshot-driven UI tests
- scripted end-to-end interaction

The PresentMon component framework augments it by supplying stable semantic IDs,
labels, state generations, and trace correlation. It does not
implement a competing test runner.

The current LLM path is read-only. A future Test Engine adapter must report
received, validated or rejected, committed store generation, and rendered
present serial for any action it introduces.

Before integration, confirm the separate Test Engine dependency's
compatibility with the pinned ImGui release.

Status: the Test Engine is **not** a dependency, so no Test Engine source,
build option, or adapter ships.
`pmon_ui` provides the `ITestAutomationAdapter` seam (stable item ids from the
component tree) that a future adapter would implement. Until then, UI state is
verified through one fixed `presentmon snapshot` bundle.

---

## 8. Metrics and series inspection

Graph histories are not copied into immutable store state on every sample. The
injected framework **`SeriesStore`** holds bounded **`SeriesBuffer`** instances keyed by recorder
series id; each buffer retains points the recorder published through **`SeriesPoints`**
records, exactly as received, over a graph window in **milliseconds** (default
5000 in the current product).

Inspection exposes:

- series and component IDs (tokens from **`SeriesSchema`**)
- points and recorder timestamp range
- units, scalar kind, and readout vs graph role
- graph window ms, capacity, and current size
- store generation and series counters (schema/points/clear applied)
- latest received value per series
- axis bounds derived for drawing from the retained window
- missing series or empty-buffer reasons
- recorder control generation last applied

The overlay inspection sections contain no mean, percentile, or other statistic
computed from the buffer. Each series entry does carry its `min` and `max` over
the retained window, emitted per series. Any other statistic about a metric is
reported by the recorder dump (`metrics.json` from **`QueryEngine`** / aggregation
state).

The recorder dump is authoritative for measurement and aggregation state. The injected framework
dump describes the exact bounded series data received and rendered by the
overlay and adds no data of its own.

---

## 9. Surface capture

An API-specific inspection feature supports:

- target-only image before PresentMon augmentation
- overlay-only image on a transparent inspection target
- composed image after overlay rendering and before present

For Vulkan, the API core defines explicit capture stages:

```text
application rendering complete
    -> target-only capture
    -> overlay augmentation
    -> composed capture
    -> downstream present
```

The capture and overlay modules rely on core stages and never call each other.
Pixel capture is enabled before swapchain creation whenever the snapshot
capability (`--enable-snapshot`, or `--agent-mode`) is set and required usage
flags are supported. Protected surfaces are never
captured.

Copies use asynchronous GPU work and bounded staging storage. The application
thread never waits for readback. Raw pixels move to `presentmon` through shared
memory; the recorder performs image encoding.

A composed capture is a swapchain image before compositor processing. It may
differ from displayed output after HDR conversion, scaling, or compositor
effects.

Every image records the UI store generation, surface ID, and present serial so
an agent can map semantic component bounds onto pixels.

---

## 10. IPC health and logs

Snapshots intentionally do not expose capture-listener state or stream logs.
The recorder writes structured JSONL directly to `--log PATH --log-format jsonl`;
each injected framework writes its own JSONL to
`--framework-log PATH --framework-log-format jsonl`. Select the recorder format explicitly
with `--log-format`. The framework-log destination is independent from the recorder
`--log` destination.

At segment end the recorder emits stable event `segment.ipc`. Its fields summarize
peer and protocol rejections, Frame loss reports, sequence gaps, peak unread
backlog, per-process present ingest, and dropped Overlay sends. Validation and
comparison parse that event after the run. Counter fields (rejections,
loss, gaps, present and per-pid ingest, denylisted presents, locks) are growth
since the previous `segment.ipc` event, or since the workload was created for
the first one, so traffic during warmup, before lock-on, and between toggled
segments is counted in the next event exactly once. `frame_connections` and
`overlay_connections` are connections accepted over the recorder lifetime,
`lock_mode` is the current mode, and `max_queued_bytes` is the peak unread
Frame backlog over the same interval. Raw measurements continue through `RawEventPublisher`;
logging is not a measurement path.

---

## 11. Inspection bundles

One recorder request captures the selected correlated items of the next present.
`snapshot` writes only `composed.png`. `dump` (agent mode) writes the items its
flags select, or every item with `-a`:

```text
presentmon snapshot --outname composed/
presentmon dump -a --outname inspection/run1
```

The `dump -a` bundle (with `--overlay`) contains, for the name `inspection/run1`:

```text
inspection/
  run1_manifest.json
  run1_ui-tree.json
  run1_metrics.json
  run1_swapchain.png
  run1_overlay.png
  run1_composed.png
```

The manifest records snapshot identity, build, timestamps, store generation,
surface, present serial, artifact paths, inspection results, and partial
failures.

---

## 12. Remote control operation

The remote control commands are read-only: `snapshot` (the composed image) and
`dump` (selected sections, agent mode only). Without `--agent-mode` the server
refuses every item except the composed image.
Agents never mutate injected framework memory, component fields, overlay state, or capture
transport state. The remote control listener is separate from the capture listener and
accepts same-user, exact-build clients only.

---

## 13. Security and performance

Agent facilities are disabled by default. Boolean `--enable-snapshot` enables
only the composed-image snapshot, with composed-only inspection (no target copy,
no offscreen target). `--agent-mode` enables the `dump` command and every
section (UI tree, metrics, and pixels), which needs the full inspection module.

Requirements:

- same-user peer validation
- no public network listener
- restrictive artifact permissions and bounded disk retention
- audit records for snapshot requests
- bounded requests, metrics, and image queues
- no synchronous GPU readback
- no inspection allocation in steady-state hooks when inspection is disabled
- no agent-facing work inside measured downstream present intervals

Pixel capture is treated as sensitive because application surfaces may contain
private information.

---

## 14. Implementation sequence

1. Common inspection identities, requests, results, manifest, and recorder CLI.
2. UI store and retained component primitives.
3. ImGui backend wrappers, semantic tree, and structured dumps.
4. Metric and graph-buffer snapshot.
5. Correlated fixed bundle.
6. Vulkan target and composed surface capture.
7. Overlay-only inspection target.
8. Future ImGui Test Engine adapter.

---

## 15. Acceptance criteria

- Product UI uses retained PresentMon components rather than direct ImGui calls
  outside approved backend adapters.
- Mutable UI state (overlay visibility) lives in the single UI store.
- Every visible component has a stable semantic ID and inspectable node.
- One snapshot correlates UI, metrics, pixels, store generation, surface, and
  present serial.
- The deferred ImGui Test Engine adapter can use stable component IDs without
  changing product UI structure.
- Surface capture never blocks the application thread and refuses protected
  surfaces.
- Recorder and layer logs are independent structured JSONL files, and
  `segment.ipc` is the post-run IPC-health authority.
- Every metric value, plot sample, and axis range in a UI tree or metrics dump
  is recorder-supplied; overlay inspection computes no statistic.
- Inspection has bounded overhead and is inert when disabled.
- Snapshot access is explicit, bounded, auditable, and mediated by
  `presentmon`.

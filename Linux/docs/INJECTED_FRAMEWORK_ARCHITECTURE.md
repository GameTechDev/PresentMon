# Injected framework architecture

Status: Current Vulkan implementation with deferred OpenGL seams

This document specifies a modular injected framework architecture for
PresentMon-Linux. An **injected framework** is one injected
PresentMon shared object that intercepts a graphics API and hosts independent
modules. The first two injected frameworks are the existing Vulkan loader layer and a future
OpenGL interposition runtime.

The proposal preserves the useful separation already present in
`VulkanLayerCore`, while making API interception, IPC, measurement, overlay, and
session injection independently extensible.

The initial implementation is Vulkan-only. OpenGL is proactively represented
in boundaries, ownership rules, naming, IPC metadata, injection selection, and
API-adapter seams so it can be added without restructuring the architecture.
GlLayerCore, the OpenGL injected framework, OpenGL measurement adapters, and the OpenGL overlay
renderer are deferred and are not initial completion requirements.

UI state, retained components, semantic inspection, surface dumps, structured
logs, LLM access, and ImGui Test Engine integration are specified in
[LLM and test accessibility and integration](LLM_AND_TEST_ACCESSIBILITY.md).
That document is the design authority for agent and UI automation concerns.

---

## 1. Goals

1. Recorder multiple independent modules in one injected framework, including:
   - frame present measurement
   - display-time measurement
   - overlay rendering (display only)
   - overlay display data and control (received from the recorder)
2. Prevent modules from including, calling, or otherwise knowing about one

   another.
3. Minimize the number of files changed when adding an intercepted API call.
4. Intercept an optional call only when at least one installed (and active) module subscribes to it.
5. Keep captured-process work minimal. The injected framework should detect and emit raw

   events; `presentmon` should perform correlation, conversion, aggregation, and
    reporting.
6. Share IPC transport, framing, lifecycle, and failure handling across modules

   and graphics APIs.
7. Allow multiple module streams to share a connection without coupling the

   modules.
8. Require every injected framework module that emits raw measurements to use one standard

   event publication framework for serialization, metadata, delivery policy,
    loss accounting, and recorder dispatch.
9. Allow Session to select Vulkan, OpenGL, or both injection mechanisms at

   process launch and handle them through one recorder-side interface.
10. Reuse API-neutral overlay UI, state, display-data, and control code while

    retaining API-specific renderers.
11. Support both direct child capture and Steam daemon capture.
12. Keep the overlay a pure display of recorder data. The overlay never displays a

    value that it measured or computed itself: every number, validity flag, and
    plot sample it shows is produced by `presentmon` (measured in Measurement,
    averaged or otherwise statistically processed in Aggregation) and
    delivered over the Overlay channel. See
    [section 12.2](#122-overlay-data-authority).

## 2. Non-goals

- Implementing OpenGL interception in the initial delivery.
- Switching graphics APIs after the captured process has started.
- Runtime loading of arbitrary third-party module shared objects.
- Hiding all differences between Vulkan and OpenGL interception.
- Moving aggregation, averaging, statistics, or derived metric calculation
  into the captured process. This includes the overlay: it has no standalone
  or fallback measurement mode.
- Guaranteeing lossless delivery when the recorder cannot keep up with a captured
process.
- Combining the Vulkan and OpenGL front ends into one injected shared object.

---

## 3. Existing architecture

The current Vulkan layer already has several properties this proposal retains:

- `VulkanLayerCore` owns loader dispatch, Vulkan object contexts, logging, and
feature fan-out.
- `IVulkanAdapter` gives optional hooks default
implementations.
- `AdapterRegistry` invokes creation and before hooks in registration
order, and teardown and after hooks in reverse order.
- Exceptions escaping a module are caught and logged by the core.
- `PresentContext` lets a feature replace present wait semaphores without
directly coordinating with another feature.
- `shared/VulkanLayer/InjectedModuleComposition.cpp` is the only layer code that knows
both present measurement and overlay features.
- Overlay and Measurement do not include each other. The repository boundary
check enforces this separation.

The current implementation also exposes the following limitations:

1. Adding a Vulkan hook requires mirrored edits in the feature interface,

   registry declaration and implementation, downstream dispatch record,
    dispatch initialization, detour, and proc-address resolver.
2. All implemented intercepts are returned even when no feature needs them.
3. Present measurement and overlay each implement their own connection,

   framing, poll loop, version handling, and disconnection policy.
4. The measurement client can block a game thread when sending.
5. The recorder capture listener combines transport, presenter selection, event

   dispatch, and Vulkan injection environment construction.
6. Vulkan-specific types appear at otherwise API-neutral Measurement and

   Session boundaries.
7. Native handles are used for frame correlation even though handles can be

   reused after destruction.
8. Module-specific environment variables are interpreted by the Vulkan

   composition root.

This proposal evolves these components rather than replacing the working
feature model wholesale.

---

## 4. Terminology

This vocabulary is authoritative for code, tests, scripts, logs, and documentation. Words not listed here
keep their everyday meaning. Where a term is reserved or narrowed, the rule is stated explicitly.

### 4.1 Processes and roles

| Term | Definition |
|---|---|
| presentmon | The program, binary, project, or CLI. Not used as the role name of a running process when disambiguation is needed. |
| recorder | The long-running presentmon process that owns a capture: Session, capture IPC, Measurement, Aggregation, and Reporting. |
| command client | A short-lived presentmon process that commands a recorder, such as `presentmon snapshot`. |
| injectee (injected process) | Any process that loads an injected framework. |
| target | The process or process tree the user intends to measure. The intent exists before presenter locking and remains afterward. |
| locked presenter | The injectee actually selected as the frame source. Used explicitly when it may differ from the target, and when discussing the locking operation itself. |
| launched process | A process started by the recorder: the direct `--` child or the Steam client. |
| child, supervisor, workload | Retained only with their narrow Session meanings: the direct `--` child, the Session launch-layout supervisor, and the `CaptureSessionWorkload` episode. They are not synonyms for target, injectee, or locked presenter. |

Avoid `application` as a process role. Use target, injectee, launched process, or calling thread, according to
the actual meaning.

### 4.2 Injected architecture

| Term | Definition |
|---|---|
| injected framework | The complete shared object loaded into each injectee for one graphics API, such as `libpmon_vulkan_layer.so`. It supports modular composition and supplies framework services. |
| API core | The API-specific interception engine inside an injected framework. It hooks graphics calls and dispatches them through adapters. |
| framework services | API-neutral facilities supplied by the injected framework: configuration, logging, identities, IPC, fork handling, and shutdown. |
| injected module | An independently composed concern: present measurement, display timing, overlay, or inspection. |
| module core | The API-neutral logic belonging to an injected module. |
| adapter | The API-specific integration between an injected module and the API core, such as `IVulkanAdapter`. |
| housekeeping adapter | The framework-owned adapter for lifecycle work that belongs to no injected module (`HousekeepingAdapter`). |
| injected module composition | The declaration that lists, selects, and orders injected modules for an injected framework (`InjectedModuleComposition`). |
| module services | The restricted framework-services interface supplied to an injected module. |
| recorder half | Recorder-side code corresponding to an injected module. |
| module protocol | Wire types shared by an injected module and its recorder half. |

### 4.3 Injection and loading

| Term | Definition |
|---|---|
| injection method | Recorder-side policy that arranges for an injected framework to be loaded. |
| injection mechanism | The platform facility an injection method uses, such as the Vulkan loader layer or a future `LD_PRELOAD` interposition. |
| Vulkan loader layer | The Vulkan loading mechanism and its loader-facing implementation. It is not a synonym for the injected framework. |

Reserve `layer` for genuine Vulkan loader-layer concepts: `VK_LAYER_*` variables, the Vulkan manifest,
`VkLayer*` types, and the `vklayer/` and `libpmon_vulkan_layer.so` artifacts.

### 4.4 IPC

| Term | Definition |
|---|---|
| recorder-to-framework, framework-to-recorder | The two capture IPC directions. |
| framework socket, framework connection | API-neutral socket and connection between an injectee and the recorder. |
| recorder listener | The recorder's listener that accepts injectee connections. |
| peer | Low-level socket and credential handling only (`SO_PEERCRED`). |
| client | Generic socket role only. Prefer injectee, recorder, or command client. |
| agent | Automation consumers and command clients. |
| inspection | The injected module that answers agent inspection requests. |

### 4.5 Reserved or narrowed terms

- `target`: the intended measured process or tree only. Use `locked presenter` for the selected frame source.
- `layer`: genuine Vulkan loader-layer concepts only (see 4.3).
- `feature`: Vulkan features or user-facing product features only. Vulkan injection units are adapters.
- `component`: retained UI components only.
- `runtime`: avoid bare use. Name framework services or the specific subsystem.
- `host`: avoid for the recorder role. Vulkan host-visible memory and the hostname keep their own meaning.

---

## 5. Architectural overview

The architecture is a five-step design, read top to bottom:

1. **The recorder applies an injection method.** Session selects an injection method per launch, such as
   direct `--` child capture or Steam daemon capture.
2. **The method uses an injection mechanism to load an injected framework into injectees.** The Vulkan
   loader layer is the mechanism for the Vulkan injected framework; `LD_PRELOAD` is a future mechanism.
3. **The injected framework contains an API core, framework services, and an injected module table.** The
   API core intercepts native calls; framework services provide configuration, logging, identities, and IPC;
   the module table selects which injected modules are composed.
4. **Each injected module consists of a module core plus API-specific adapters.** Modules are API-neutral in
   their core and talk to the API core only through adapters. The housekeeping adapter owns lifecycle work.
5. **The recorder receives data from injectees, distinguishes the target from the locked presenter, and
   performs measurement processing and reporting.** Injectees publish raw events over framework-to-recorder
   IPC. The recorder decides which injectee is the locked presenter for the target, then measures, aggregates,
   and reports.

```mermaid
flowchart TB
  subgraph Recorder["Recorder (presentmon process)"]
    Method["Injection method"]
    Listener["Recorder listener"]
    Reactor["Recorder reactor"]
    Arbiter["Presenter arbiter (locked presenter)"]
    Measurement["Measurement, aggregation, reporting"]
  end

  subgraph Injectee["Injectee"]
    Mechanism["Injection mechanism (Vulkan loader layer)"]
    subgraph Framework["Injected framework"]
      Table["Injected module table"]
      ApiCore["API core"]
      Services["Framework services"]
      subgraph Modules["Injected modules"]
        Present["Present module: core and adapter"]
        Overlay["Overlay module: core and adapter"]
        Inspection["Inspection module: core and adapter"]
      end
    end
  end

  Method --> Mechanism
  Mechanism --> Framework
  Table --> Modules
  Modules --> ApiCore
  Modules --> Services
  Services -->|"framework-to-recorder IPC"| Listener
  Listener --> Reactor
  Reactor --> Arbiter
  Arbiter --> Measurement
  Method -.->|"recorder-to-framework IPC"| Services
```

The architecture has four independent axes:

1. The API core intercepts native calls and fans them out to adapters subscribed to each hook. It knows
   nothing about injected modules.
2. Each injected module has one adapter per graphics API and an API-agnostic module core. Each module defines
   its own narrow adapter-to-core contract; there is no universal sink interface.
3. The framework services supply logging, configuration, process lifecycle, and IPC channels.
4. Recorder halves decode channel protocols and feed Measurement, Overlay, and Session policies.

---

## 6. Proposed repository layout

Names are provisional but illustrate dependency direction.

| Path | CMake target | Namespace | Responsibility |
|---|---|---|---|
| `PresentMon/libs/Ipc/` | `pmon_ipc` | `pmon::lin::ipc` | Standalone Asio transport, cereal serialization, channels, raw-event publication, and recorder reactor |
| `PresentMon/libs/InjectedFramework/` | `pmon_injected_framework` | `pmon::lin::ifr` | API-neutral injected framework services: config, module services, identities, and housekeeping |
| `PresentMon/libs/InjectedFramework/vulkan/` | `pmon_vulkan_layer_core` | `pmon::lin::vlay` | Vulkan layer runtime and adapter host (not a module): dispatch, native hooks, contexts, edit builders, and the adapter registry |
| `PresentMon/libs/GlLayerCore/` (future) | `pmon_gl_layer_core` | `pmon::lin::glay` | Deferred GLX/EGL interposition, contexts, surfaces, and native hooks |
| `PresentMon/libs/Measurement/Providers/PresentProvider/` | `pmon_provider_present` (recorder), `pmon_present_proto`, `pmon_injected_module_present_vulkan` (`module/vulkan/`, injected) | `pmon::lin::msr::present`, `msr::present::vk` | API-neutral present events and streams; the recorder provider and the injected Vulkan present adapter live together |
| `PresentMon/libs/Measurement/Providers/DisplayTimingProvider/` | recorder provider and per-API adapters | `pmon::lin::msr::display` | Raw display timing capture and recorder processing |
| `PresentMon/libs/Overlay/module/ui/` | `pmon_ui` | `pmon::lin::ui` | UI store, retained components, ImGui backend, and semantic inspection (API-neutral, shared by the Vulkan and GL modules) |
| `PresentMon/libs/Overlay/` | proto, session, recorder, and the `module/vulkan` renderer targets | `pmon::lin::ovl` | Flat sources: API-neutral overlay behavior (session half, injected) and the presenter-side recorder (never injected); API renderers under `module/` |
| `PresentMon/libs/Session/src/` (`InjectionMethod`, `InjectionEnvironment`) | Session-private sources | `pmon::lin::ses::inj` | API-neutral injection policy: the method interface, the factory, auto and explicit selection, and the child environment builder |
| `PresentMon/libs/InjectedFramework/vulkan/session/` | `pmon_vulkan_session` (host-linked) | `pmon::lin::vlay::ses` | Std-only Vulkan runtime knowledge for Session: layer identity, runtime directory validation, and loader environment edits (section 6.2) |
| `PresentMon/shared/VulkanLayer/` | `pmon_vulkan_layer` | `pmon::lin::vlay` | Vulkan loader exports and composition root |
| `PresentMon/shared/GlLayer/` (future) | `pmon_gl_layer` | `pmon::lin::glay` | Deferred OpenGL interposition exports and composition root |

The overlay wire records are `PresentMon/libs/Overlay/include/OverlayProto.h`
(`pmon_overlay_proto`, namespace `pmon::lin::ovl`). Overlay headers are flat under
`Overlay/include` and `Overlay/src`; no `proto/` or `session/` subdirectories remain.

### 6.1 Dependency rules

- API cores may include the injected framework runtime target but never a module.
- A module may include the injected framework runtime target, its own protocol, IPC, and at most one
native API core.
- Modules never include one another.
- IPC includes CommonUtilities, standalone Asio, cereal, and platform headers;
it does not depend on Measurement, Overlay, Session, or an API core.
- Recorder-side Measurement never includes VulkanLayerCore or GlLayerCore. The injected adapters under `Providers/<provider>/module/<api>/` (present and any later provider module) are the exception: they are linked only into the injected framework. Public headers of a provider with a `module/` directory are checked against the injected-framework rules too.
- Session owns injection policy but does not decode module messages.
- Shared injected framework targets are composition roots and may link modules.

These rules should be added to `scripts/check-lib-include-boundaries.sh`.

### 6.2 Per-API split convention

Each graphics API has up to three parts. The part a file belongs to is decided by its directory:

| Part | Location | Linked into | Holds |
|---|---|---|---|
| Injected core | `InjectedFramework/<api>/` (for example `vulkan/`) | the injected shared object, hidden visibility | Hooks, dispatch, and the adapter host; loader entry points live in the `shared/` composition roots |
| Session-facing | `InjectedFramework/<api>/session/` (for example `vulkan/session/`) | `pmon_session` (host) | Std-only knowledge of how the runtime loads into a child: identity, runtime validation, and environment edits |
| Policy | `Session/src/` (flat: `InjectionMethod`, `InjectionEnvironment`) | `pmon_session` | API-neutral selection, the method interface, the factory, and the environment builder |

Rules:

- A Session-facing target is host-linked and std-only. It includes nothing from Session, Ipc, Vulkan, spdlog, or nlohmann, and never the layer core. It is never linked into an injected object.
- Session links `pmon_<api>_session`. It never links or includes `pmon_<api>_layer_core` or the layer's headers.
- Session-facing edits are plain data (`InjectedFramework/EnvironmentEdit.h`): a method returns `Set` or `PrependPath` edits. Session applies them in order to one builder, so entries that several APIs contribute compose instead of overwriting each other.
- In this section, "session" names the host-side Session-facing half. It is unrelated to the Overlay "session half", which is the injected side.
- A future OpenGL method follows the same shape: `InjectedFramework/gl/session/` holds its preload and soname knowledge, and Session gains one `IInjectionMethod` implementation in its flat sources.

The boundary script enforces these rules (`VulkanSessionFacing`, `InjectedFrameworkNoSessionFacing`, `SessionNoLayerCore`, and the injected-tree rules in `scripts/check-lib-include-boundaries.sh`).

---

## 7. Module and hook model

### 7.1 Native hooks and component adapters

Every API core exposes its own native feature interface. Native hooks contain
the actual API handles, structures, dispatch functions, and per-call mutable
state needed by components that operate on graphics resources.

There is no API-neutral observation framework and no universal sink. Each
component has a small adapter per API and an API-agnostic core with its own
narrow contract:

- Present: `msr::present::vk::VulkanPresentAdapter` (an `IVulkanAdapter`)
classifies `VkResult`, maps native handles to integers, and emits the
`PresentProto.h` payloads through the Frame channel, skipping emission once the
runtime quiesced.
- Overlay: `ovl::vk::VulkanOverlayAdapter` owns an `ovl::OverlaySession` and the
Vulkan renderer over the same frame contract (`BeginFrame`, `RenderFrame`,
`FrameDone`, `AnswerUndrawn`).
- Inspection: `insp::vk::VulkanInspectionAdapter` over the shared inspection port.

Wire payloads (`msr::present::*`) hold only plain values: core-assigned ids,
timestamps, serials, numeric results, and native-handle debugging metadata.
A unit test enumerates their fields to keep retainable native objects out.

Native hooks carry full Vulkan or OpenGL call details. Examples include:

- Vulkan device creation editing
- Vulkan swapchain creation editing
- Vulkan `pNext` chain editing
- Vulkan queue submission
- OpenGL context make-current
- GLX or EGL swap
- API-specific overlay rendering

Housekeeping has an explicit home instead of a fan-out. A runtime-owned
`vlay::HousekeepingAdapter` (in `shared/VulkanLayer`, registered first so its after
and teardown hooks run last) flushes the Frame channel at context teardown and
arms a pending inspection request at present start.

Adapters are preferred over one class implementing both Vulkan and OpenGL
feature interfaces, which would pull both API header and link dependencies into
one component, and over a type-erased `IBackendSurface`, which would accumulate
API operations and move coupling into a nominally neutral layer.

### 7.2 Stable core-assigned identities

The API core assigns:

- a monotonically increasing `ContextId`
- a monotonically increasing `SurfaceId`
- a 1-based present serial per surface

These values are never reused within a process. Native object handles are
included as debugging metadata only and are not correlation keys.

`msr::present::PresentObserved` carries the surface id, serial, call start and
end timestamps, numeric queue and swapchain handle values, image index, native
result, and a portable `PresentStatus`.

Native queue, context, swapchain, drawable, and surface handles remain in the
API core and native features. If a numeric native handle is needed for
debugging or exported compatibility data, the adapter copies its value into
the payload. That value never conveys ownership or permission to use the native
object.

The core records `callStartNs` and `callEndNs` around only the downstream
present or swap call. Module work is excluded from the measured interval.

### 7.3 Explicit subscriptions

Features declare the hooks they override. The registry builds a subscriber list for each hook during composition. A
hook is one of four kinds, the hook tiers of section 7.8:

- generic observers, `Before<&D::Cmd>` and `After<&D::Cmd>`, on any device command (section 7.7)
- bespoke Lifecycle hooks: virtuals that receive a core-tracked object (`DeviceContext`, `SwapchainContext`)
- bespoke Mutate hooks: virtuals that may change a create-info structure or a present stage through a core-owned builder
- instrument handlers, `InstrumentBefore` and `InstrumentAfter`, which may write allowlisted commands into the observed
  command buffer (section 7.7)

A bespoke hook is subscribed with `hooks.Subscribe<&IVulkanAdapter::LifecycleDeviceCreated>()`. A generic observer
is subscribed with `hooks.Before<&VkuDeviceDispatchTable::QueuePresentKHR>(fn)` or `hooks.After<...>(fn)`.

The bespoke virtuals are the only ones listed on `IVulkanAdapter`. Each one is a default no-op, and its name and
signature fix its tier. Section 7.8 has the naming rules, the slot grid, and the checklist for adding one.

```cpp
class IVulkanAdapter
{
public:
	virtual ~IVulkanAdapter() = default;
	[[nodiscard]] virtual std::string Name() const = 0;
	virtual void Subscribe(HookSet& hooks) = 0;

	// Mutate, device: additive extension requests before vkCreateDevice.
	virtual void MutateDeviceCreateInfo(const PhysicalDeviceContext&, DeviceCreateEdit&) {}
	// Lifecycle, device: after vkCreateDevice succeeded; before vkDestroyDevice.
	virtual void LifecycleDeviceCreated(const DeviceContext&) {}
	virtual void LifecycleDeviceDestroying(const DeviceContext&) {}
	// Mutate, swapchain: additive usage before vkCreateSwapchainKHR.
	virtual void MutateSwapchainCreateInfo(const DeviceContext&, SwapchainCreateEdit&) {}
	// Lifecycle, swapchain: before vkDestroySwapchainKHR, for modules that must call the driver.
	virtual void LifecycleSwapchainDestroying(const DeviceContext&, const SwapchainContext&) {}
	// Mutate, present stages in call order.
	virtual void MutatePresentTargetComplete(PresentContext&) {}
	virtual void MutatePresentAugment(PresentContext&) {}
	virtual bool MutatePresentRenderAugmentation(const PresentContext&, const AugmentationTarget&) { return false; }
	virtual void MutatePresentComposed(PresentContext&) {}
};
```

Subscriptions are keyed by member-function pointer rather than by a parallel `HookId` enumeration: `HookKeyOf<&F::Hook>()`
returns a descriptor whose address is the key, and the describe output names it from the same member name. The registry
provides one templated fan-out operation instead of one `Notify*` method per hook. It retains:

- forward order for creation, edit, and before hooks
- reverse order for teardown and after hooks
- exception isolation and logging

`Subscribe` is non-const because observer handlers may capture `this`. The registry retracts every published handler
list before it destroys the adapters, so the handlers never outlive the adapter. The call declares subscriptions only:
handlers run later, from the detours.

Subscriptions are immutable after the loader starts resolving function pointers. A disabled module can remain subscribed
and idle because applications cache returned function pointers.

### 7.4 Adding a Vulkan hook

Downstream Vulkan dispatch is represented by a complete generated dispatch table. Prefer the Vulkan Utility Libraries
dispatch table if it satisfies the supported SDK range; otherwise generate an equivalent table from `vk.xml`.

An intercept table maps the Vulkan function name to:

- the detour function
- the associated hook subscription keys
- whether the core always requires the intercept
- whether the core detour also runs observers (`coreObservable`, for the three present and swapchain rows)

The proc-address resolvers return a detour only when:

1. the downstream implementation exposes the call, and
2. the call is core-required or at least one installed feature subscribed.

There are two ways to add a command, and neither needs a change to dispatch records, proc-address branching, registry
declarations, registry implementation, composition roots, or existing modules.

Observing a command the core does not route needs no core edit at all. The module subscribes a generic `Before` or
`After` in its own `Subscribe` (section 7.6, step 4), and the registry owns the row.

Routing a command the core must own needs:

1. one detour source file under `src/detours/`, which routes the call and runs the observers the row allows
2. one intercept table row in `src/InterceptTable.cpp`, with `coreObservable` only when observers may attach to it
3. one bespoke virtual method only when a module must receive a core-tracked object. Such a hook is a Lifecycle or a Mutate
   hook and follows the checklist in section 7.8. A generic observer never needs a new virtual.

### 7.5 Core-owned edit builders

Independent modules can still conflict through mutable API structures. All
shared mutation therefore goes through core-owned additive builders.

Examples:

- `DeviceCreateEdit::RequireExtension`
- `DeviceCreateEdit::ChainAdapter<T>`
- `SwapchainCreateEdit::AddUsage`
- `PresentEdit::ChainPresentInfo<T>`
- `PresentContext::ReplaceWaitSemaphores`

Builders own temporary storage, deduplicate requests, validate incompatible
changes, and produce one downstream structure. A module must not retain a
pointer into another module's edit or directly rewrite a chain owned by the
application.

No module may suppress or replace the downstream call.

### 7.6 Adding an injected module

An injected module is a directory with `module/vulkan/` sources: an `IVulkanAdapter`, optional observed device
commands, and one CMake call. Shared files do not list modules. The layer composition root links every registered
module whole-archive, so each module's static registrar runs when the layer loads, and the composer
(`shared/VulkanLayer/src/InjectedModuleTable.cpp`) walks the registry without naming any module.

Self-registration: the adapter `.cpp` declares a factory and a `VulkanModuleRegistrar` in its anonymous namespace.
`RegisteredVulkanModules()` returns the modules sorted by order and then token, so composition is deterministic across
link orders. The composer runs a factory only when the module's token is requested (`PMON_MODULES`, or a provider's
`RequiredInjectedModules`). Module orders are spaced so new modules slot in without renumbering: present 100, overlay 300,
inspection 400, inspection-composed 410.

Checklist for a new module `<name>` with adapter `Vulkan<Name>Adapter`:

1. Token: a provider's own token goes in its proto header, as a `k<Name>Module` constant does. The shared
`libs/InjectedFramework/include/InjectedFramework/FrameworkEnvironment.h` holds only the tokens that session policy
requests (present, overlay, inspection, inspection-composed). Add a token there only for such a module. Reuse an existing
token otherwise.
2. Adapter: write `module/vulkan/Vulkan<Name>Adapter.h` and `.cpp`. Implement `Name()` and `Subscribe(HookSet&)`, and
override only the hooks subscribed in `Subscribe`; the other hooks are inline no-ops in `IVulkanAdapter.h`.
3. Registrar: in the adapter `.cpp` anonymous namespace, define the factory and the registrar:

```cpp
namespace {
std::unique_ptr<vlay::IVulkanAdapter> Create<Name>_(vlay::ModuleInstallContext& context)
{
	return std::make_unique<Vulkan<Name>Adapter>(context.runtime.Services());
}
const vlay::VulkanModuleRegistrar k<Name>Registrar{vlay::VulkanModuleInfo{
	.token = ifr::k<Name>Module,
	.order = 250,
	.create = &Create<Name>_,
}};
} // namespace
```

4. Observed device commands (only when the module needs a Vulkan device command the core does not route): subscribe in
`Subscribe` with `hooks.Before<&VkuDeviceDispatchTable::QueueSubmit>(fn)` or `hooks.After<...>(fn)`. A handler takes
`const vlay::ObserveContext&`, then the command's arguments as the Vulkan PFN declares them. An `After` handler on a
`VkResult` command takes the result right after the context. The context gives the device facts (`Device()`,
`Present()`, `Swapchain()`, `SurfaceOf`), and the allowlisted queries (`Query` and `Enumerate`, section 7.8). It has no
dispatch table, so a generic handler cannot call the driver. A handler that must write into a command buffer uses the
instrument forms instead (section 7.7). The registry then owns an observe row for the command, and the generic detour
forwards each call exactly once, so no core edit is needed. A handler that throws is isolated and counted per adapter
and hook. The row is handed out only for a known device whose downstream exposes the command.

Core-owned commands take observers differently. The three rows marked `coreObservable` (`vkCreateSwapchainKHR`,
`vkDestroySwapchainKHR`, `vkQueuePresentKHR`) run their observers from the core detour itself, and the row enables when
an observer subscribes. Observers on any other core-owned row are rejected with an error log. Facets pass the state the
core already tracks: on `vkCreateSwapchainKHR` the After handler gets the swapchain facet on success only, and on
`vkDestroySwapchainKHR` the Before and After handlers get the retired swapchain (or none). The facets are valid only during
the handler call, so a handler that keeps anything copies it.

5. CMake: in the module's own `CMakeLists.txt`, call
`pmon_add_injected_module(<name> API vulkan SOURCES module/vulkan/Vulkan<Name>Adapter.cpp [LINK <targets...>])`.
The helper (`cmake/PmonInjectedModule.cmake`) creates `pmon_injected_module_<name>_vulkan` and appends it to the list
that `shared/VulkanLayer` links whole-archive. Do not edit `shared/VulkanLayer` or `InjectedModuleTable.cpp`.
A module's headers and libraries reach the unit tests through `pmon_vulkan_injected_modules`, which links every module
the helper registered, so a module's unit tests need no edit to `tests/unit/CMakeLists.txt`.
6. Session requests: a recorder provider that consumes the module registers it with
`RegisterPrimaryStreamProvider(priority, factory, {<token>})`, and `RequiredInjectedModules()` puts the token into the
session's requested modules. Overlay and inspection tokens are still requested by policy in
`Session/src/InjectionMethod.cpp`. The provider's record types go into the Frame channel too: declare each one at
namespace scope beside the provider's consumer with `const bool kDeclared = ipc::RegisterRecordDeclaration<T>();`. The
channel then decodes and drops those records until the consumer binds, instead of closing the connection (section 10.1).
7. Boundaries: the adapter header stays private to the module. `scripts/check-lib-include-boundaries.sh` rejects
`Vulkan*Adapter.h` includes in the layer core and the injected framework, and rejects overlay, session, UI, and
inspection includes from every provider's `module/vulkan` directory.
8. Tests: unit tests cover the adapter through an `AdapterRegistry` built from it and the fake driver and chain in
`tests/unit/VulkanFakeChain.h` (`vulkan_observe_test.cpp` is the model). The goldens are derived, not hand-edited:
`tests/unit/golden/intercepts/<vk>.json` holds one file per entry point, and `tests/unit/golden/hooks/<Hook>.json` holds
one file per hook with a subscriber. Regenerate both with `PMON_UPDATE_GOLDEN=1 ctest -R "intercept golden|production layer compositions"`
and review the diff before committing it. A new subscriber changes only the files for the hooks it subscribes. A merge
conflict in a golden file is resolved by rerunning that command on the merged tree, never by hand.

### 7.7 Observe and instrument

Observe is the default. A generic observer (`hooks.Before<&D::Cmd>` or `hooks.After<&D::Cmd>`) sees a device command's
arguments and result, and changes nothing: it gets an `ObserveContext`, a read-only view with no downstream dispatch
table, so it cannot call the driver. The only downstream calls it can make are the allowlisted queries of section 7.8.

A module that must write into a command buffer the application is building, for example to add a timestamp or a debug
label, subscribes with `hooks.InstrumentBefore` or `hooks.InstrumentAfter` instead. This is the instrument tier
(section 7.8). It is a declared capability, not an exception to the observe rules: the core still owns every detour, and
the subscription's signature says what the handler may write.

Rules for an instrument handler:

1. Signature: `void(const vlay::InstrumentContext&, args...)`, the command's arguments as for a generic handler, and the
   command must take a `VkCommandBuffer` first. The context exposes the device facts and the observed buffer. Its only
   downstream call is `InstrumentContext::Insert`, which accepts the commands in `kInstrumentCommand`
   (`VulkanLayerCore/InstrumentCommands.h`): timestamps, query pool begin, end and reset, debug labels, and buffer markers.
   The context has no dispatch table, so no other call can leave it.
2. Deny list: the core rejects an instrument handler on `vkBeginCommandBuffer` before the call, on `vkEndCommandBuffer`
   after the call, and on `vkResetCommandBuffer` at either timing, because the buffer is not in the recording state at
   those points. The list is one reviewed place: `InstrumentDenied` in `VulkanLayerCore/Observe.h`.
3. An instrument handler writes only into the command buffer it was given. It leaves application-visible state alone: the
   arguments, the result, the pools, and the objects the application bound. It never changes whether the application's
   call happens or what it returns.
4. Compile time: `ObserveAccepts` (in `Observe.h`) constrains the four subscription methods. A generic handler that takes
   an `InstrumentContext`, an instrument handler that takes an `ObserveContext`, or an instrument subscription outside the
   rules above does not compile.
5. Duplicates: one subscription per command and timing across both kinds. A second one drops the adapter's hooks, as a
   repeated generic subscription does.
6. Ordering and isolation: generic and instrument handlers of one command share one order (registration order for Before,
   reverse for After), and a throwing handler is isolated and counted exactly as for generic handlers.
7. Threads: an instrument handler runs on the application's thread inside the call. It must be safe under the same
   concurrency as the application's calls, and Vulkan's external synchronization of the command buffer applies to what
   it writes.
8. Review and describe: an instrument subscription is named in its change description, with what it writes and the
   buffer state it relies on, and it has a unit test that the written command lands once through the downstream
   dispatch. The layer describe output lists it in the hook's `instrumenters` field (a subset of `subscribers`). The
   field is omitted for hooks with no instrument subscriber, so plain-only goldens keep their shape.

Before an instrument subscription is merged, it is also run under the Vulkan validation layer, which is the independent
check that each written command is valid in the state of the buffer it was written into. The validation layer must sit
below the PresentMon layer in the instance chain (`VK_INSTANCE_LAYERS=VK_LAYER_PMON_present:VK_LAYER_KHRONOS_validation`).
An instrument handler's inserts leave through the device's downstream dispatch, the next layer down, so a validation layer
above the PresentMon layer never sees them: a run with it above reported nothing, even for a deliberately invalid write.

Intended uses, none of which is in tree yet: GPU timestamps, pipeline-statistics and occlusion queries, performance
queries, debug labels, and crash breadcrumbs written into a module-owned buffer.

Status: the instrument tier is a capability with no in-tree user. Its first user has three duties before merging. It runs
the device-validation check above. It coordinates resources: a query pool or buffer the module creates is owned by the
module and released under `LifecycleDeviceDestroying`, not at the end of the recorded command. It passes live validation
(section 20.3), so the buffer writes are shown not to change the application's frames.

### 7.8 Hook tiers

Every hook belongs to exactly one tier. The tier decides what the handler may do, and it is the first thing a reviewer
checks.

| Tier | Hooks | Class | What a handler may do |
| --- | --- | --- | --- |
| Observe, generic | `Before<&D::Cmd>`, `After<&D::Cmd>` on any device command | none | read the arguments, the result, the facets, and allowlisted queries; never call the driver |
| Lifecycle, bespoke | `Lifecycle<Object>Created`, `Lifecycle<Object>Destroying` | (a) | receive a full `DeviceContext` or `SwapchainContext` (const); create and destroy the module's own objects, including driver calls; never change application-visible state |
| Mutate, bespoke | `Mutate<Object>CreateInfo`, `MutatePresent<Stage>` | (b) | make additive requests through core-owned builders; present stages chain GPU work and present-info structures, replace waits, and render into the augmentation target |
| Instrument, templated | `InstrumentBefore`, `InstrumentAfter` on a command with a command buffer | none | write allowlisted commands into the command buffer being recorded, through `InstrumentContext::Insert` only (section 7.7) |

The capability ladder runs from the least power to the most. A module takes the lowest rung that does its job: observe,
then instrument, then mutate create-info, then mutate present, then lifecycle when it must hold an object or call the
driver at a core-tracked point. Each rung needs a review that the lower ones cannot meet the need.

Rules that every tier obeys:

- A generic handler never calls the driver, not even through a `DeviceContext` stashed from `LifecycleDeviceCreated`. The
  core hands out the full context to Lifecycle hooks, so nothing in the type system stops a generic handler from calling
  through a stored copy. This is forbidden by review, and the rule is stated here so it is not rediscovered. Overlay and
  inspection keep the full context they receive in `LifecycleDeviceCreated`, for their own Lifecycle work, so they are the
  modules that could slip.
- Swapchain teardown: a module that only reads uses `Before<vkDestroySwapchainKHR>`. A module that must wait on or destroy
  its own objects bound to the swapchain's images uses `LifecycleSwapchainDestroying`. A generic observer of
  `vkDestroySwapchainKHR` cannot use `SurfaceOf` on the swapchain it destroys, because the core removes the swapchain
  before the Before handlers run. It reads the swapchain facet instead.
- Destroy observers also see the leaked swapchains that `vkDestroyDevice` retires: the core calls a synthetic
  `Before` and `After` of `vkDestroySwapchainKHR` for each one, with no allocator and no downstream call. The test
  `core-observable leaked swapchains get a synthetic destroy pair` in `vulkan_observe_test.cpp` covers this path.
- Facets (`ObserveFacets`) are valid only during the handler call. Create After has the swapchain facet on success
  only. Create Before has no facet. Destroy Before and After have the retired swapchain facet, or none.

#### Naming convention

There are four name forms, one per kind of hook:

- Generic observe: bare `Before` and `After<&D::Cmd>`.
- Lifecycle: `Lifecycle<Object><Created|Destroying>`, an event on a core-tracked object. The tense says which side of the
  downstream call it runs on: `Created` after the create, `Destroying` before the destroy.
- Mutate: `Mutate<Target>`, where the target is what the handler changes: a create-info structure
  (`Mutate<Object>CreateInfo`, always before the create), or a present stage (`MutatePresent<Stage>`).
- Instrument: `InstrumentBefore` and `InstrumentAfter<&D::Cmd>`, the templated pair that mirrors the generic
  `Before` and `After` timing. It is not called "Mutate", because it does not allow general mutation.

The bespoke inventory, with the name each hook had before the class-prefixed rename in the parentheses where it
changed:

| Hook | Class | Slot |
| --- | --- | --- |
| `LifecycleDeviceCreated` (`OnDeviceCreated`) | (a) | device, after create |
| `LifecycleDeviceDestroying` (`OnDeviceDestroying`) | (a) | device, before destroy |
| `LifecycleSwapchainDestroying` (`OnSwapchainDestroying`) | (a) | swapchain, before destroy |
| `MutateDeviceCreateInfo` (`EditDeviceCreate`) | (b) | device create info |
| `MutateSwapchainCreateInfo` (`EditSwapchainCreate`) | (b) | swapchain create info |
| `MutatePresentTargetComplete` (`OnTargetComplete`) | (b) | present, target complete |
| `MutatePresentAugment` (`BeforePresent`) | (b) | present, augmentation |
| `MutatePresentRenderAugmentation` (`RenderAugmentation`) | (b) | present, augmentation render |
| `MutatePresentComposed` (`OnComposed`) | (b) | present, composed |

The naming rules are checked by `tests/unit/vulkan_hook_tier_test.cpp`: class (a) names are
`Lifecycle<Object>(Created|Destroying)`, class (b) names are `Mutate<Object>CreateInfo` or `MutatePresent<Stage>`, and
`<Object>` is `Instance`, `Device`, or `Swapchain`. The same test requires that the intercept table publishes exactly
the inventory among its non-observe hooks, and that exactly three rows are `coreObservable`.

Naming decisions: "Edit" and "Compose" are dropped from Mutate names, because the target already says what kind of
mutation it is. `BeforePresent` became `MutatePresentAugment`, so the bare "Before" is reserved for the generic tier, where
`Before<vkQueuePresentKHR>` also exists. The docs call the instrument capability "instrument", not "record", because
"record" collides with PresentMon's recorder process and the `*RecorderProvider` classes. Edit builder types
(`DeviceCreateEdit`, `SwapchainCreateEdit`) and context types keep their names.

#### Slot grid

Each core-tracked object has at most three bespoke slots: `Mutate<Object>CreateInfo` (before create),
`Lifecycle<Object>Created` (after create), and `Lifecycle<Object>Destroying` (before destroy). The present operation has
the `MutatePresent<Stage>` slots. A slot gets a hook only when a module needs it and the generic tier cannot serve it,
because the command is not a device command or the module must call the driver. Every empty cell has a stated reason. A
new bespoke hook must fill one of these slots or add a row here deliberately.

| Object | Mutate before create | Lifecycle after create | Lifecycle before destroy | After the operation |
| --- | --- | --- | --- | --- |
| Instance | empty: no module needs instance extensions or layers | empty now: no instance lifecycle hook is subscribed (`vkCreateInstance` is not a device command) | empty now: no instance lifecycle hook is subscribed | n/a |
| Device | `MutateDeviceCreateInfo` | `LifecycleDeviceCreated` (`vkCreateDevice` takes a physical device, so it is not observable) | `LifecycleDeviceDestroying` (`vkDestroyDevice` stays core-only; overlay and inspection destroy their objects there) | n/a |
| Swapchain | `MutateSwapchainCreateInfo` | empty: every consumer only records state, so `After<vkCreateSwapchainKHR>` serves it | `LifecycleSwapchainDestroying` (overlay and inspection call the driver); read-only consumers use `Before<vkDestroySwapchainKHR>` | n/a |
| Present | `MutatePresentTargetComplete`, `MutatePresentAugment`, `MutatePresentRenderAugmentation`, `MutatePresentComposed` | n/a | n/a | empty: `After<vkQueuePresentKHR>` serves it |

#### Allowlists

Two allowlists decide what generic and instrument handlers may send to the driver. Both are closed by default: a command
is allowed only when a reviewed specialization says so.

- Queries: `kObserveQuery<&VkuDeviceDispatchTable::Cmd>` in `VulkanLayerCore/ObserveQuery.h` lets `ObserveContext::Query`
  and `Enumerate` call a command. The rule is Get and Enumerate commands only: a query changes no state, creates no object,
  waits on nothing, and blocks on nothing. The specializations live in one header per domain under `VulkanLayerCore/Queries/`
  (`PhysicalDevice.h`, `Swapchain.h`), aggregated by `ObserveQueries.h`. Procedure: add one reviewed specialization line in
  the domain header (a new domain gets its own header and one include line in `ObserveQueries.h`), then add a unit test that
  the query answers through the fake chain.
- Instrument commands: `kInstrumentCommand<&VkuDeviceDispatchTable::Cmd>` in `VulkanLayerCore/InstrumentCommands.h` lets
  `InstrumentContext::Insert` record a command. The rule is only commands that write into module-owned query pools or
  buffers, or that add debug annotations. Never draws, dispatches, copies, barriers, binds, or state setters, because those
  change what the application's own commands see. Procedure: one reviewed specialization line, plus the instrument test.

#### Cross-module identities

The core assigns the identities listed in section 7.2 (`ContextId`, `SurfaceId`, present serial), and modules only read
them. The core assigns no other ids. A module that needs its own identity mints it privately: a 1-based, monotonically
increasing counter it owns, and it never reuses a value. Another module never keys its state by a value minted elsewhere,
and a payload that crosses to another module carries the core id or the module's own id with its name.

#### Checklist for adding a bespoke hook

1. Virtual: declare the hook on `IVulkanAdapter` with a default no-op and a tier comment (Lifecycle or Mutate). Its name
   fills one grid slot: `Lifecycle<Object>Created`, `Lifecycle<Object>Destroying`, `Mutate<Object>CreateInfo`, or
   `MutatePresent<Stage>`. A new object row or a new name form is a deliberate change to the naming rules and the grid.
2. Context: add the data as additive fields, or a new context type, in `LayerContexts.h`. Copy anything the application
   owns, because its pointers die after the call.
3. Dispatch: call the hook from the owning detour file under `src/detours/`, in the documented order (registration order
   for Created and Mutate, reverse for Destroying).
4. Intercept key: add the hook key to the row's hook array in `src/InterceptTable.cpp`. For a core-required row, such as
   `vkCreateInstance`, the key only feeds describe and goldens, since the row is always enabled.
5. Tests: add the hook to the inventory in `vulkan_hook_tier_test.cpp`, add a core test, extend `VulkanFakeChain.h` if
   the test needs a new input, and regenerate the goldens with `PMON_UPDATE_GOLDEN=1`.
6. Docs: add the row to the inventory and the slot grid in this section, and update the naming table if a form is new.

Adding a hook fails `vulkan_hook_tier_test.cpp` until steps 5 and 6 are done, on purpose.

---

## 8. Injected framework

`pmon_injected_framework` is statically linked into each injected framework shared object. The
Vulkan and OpenGL injected frameworks therefore have independent runtime instances even when
both are loaded into one process.

The runtime provides:

- parsed, immutable `PMON_*` framework configuration
- isolated injected framework logging
- explicit housekeeping entry points (present end, context teardown)
- core-assigned identity allocation
- lazy IPC client channels
- standard raw-measurement event publication
- process and thread identity helpers
- fork handling
- exit-time quiescing

```cpp
class ModuleServices
{
public:
	[[nodiscard]] GraphicsApi Api() const;
	[[nodiscard]] const FrameworkConfig& Config() const;
	[[nodiscard]] ipc::RawEventPublisher& RawEvents();
	[[nodiscard]] ipc::ControlChannel& Control(ipc::ChannelKind kind);
};
```

Modules do not open sockets, construct archives, choose connection instances,
or implement retry and drop behavior. `RawEvents` maps the event's C++ traits
to the appropriate shared channel and delivery policy. Calling `Control` with
the same kind returns the same logical channel within that injected framework.
Modules can therefore share connections without knowing about one another.

The composition root contains a static table of available modules for its API.
`PMON_MODULES` selects enabled rows. The table order defines hook order.

---

## 9. IPC architecture

### 9.1 Transport

Continue using Unix abstract-namespace `SOCK_SEQPACKET` sockets. They preserve
message boundaries and work across the current Steam container arrangement
when the network namespace is shared.

Standalone Asio is the single socket and event-loop implementation in both
`presentmon` and the injected frameworks. It is integrated as a pinned, header-only
dependency with `ASIO_STANDALONE`; no Boost, SSL, or dynamically linked Asio
runtime is required. Asio types remain private to `pmon_ipc`.

The two sides use the same connection and endpoint implementation with
different execution modes:

- `presentmon` uses one `asio::io_context` thread, asynchronous accept and
receive, and serialized asynchronous sends.
- An injected framework sends immediate outbound events synchronously and non-blockingly.
- An injected framework lazily starts one shared `io_context` thread when any active channel
receives recorder messages or uses asynchronous delivery.
- A high-volume shared-memory data plane continues to use the Asio socket for
setup, descriptor transfer, notification, and lifetime control.

The injected framework I/O thread validates and decodes incoming records and dispatches them to
per-message **`SetRecordHandler`** callbacks registered by modules (overlay
**`OverlayChannelClient`**, inspection, and similar). Handlers update pure data
structures (**`SeriesStore`**, control inboxes); they never invoke graphics APIs
or module hooks. Modules consume that state at their next declared safe API
hook (**`OverlaySession::BeginFrame`** for overlay control). A measurement-only
injected framework with only outbound immediate channels and no record handlers starts no
thread.

All captured-process sends are non-blocking. A full socket queue must never
stall a game thread. Error-code overloads are used at API boundaries so Asio
exceptions never cross an intercepted graphics call.

One recorder listener is advertised through:

```text
PMON_IPC_SOCKET=@pmon/...
```

Each injected framework opens at most one connection per channel kind. The Hello record names
the channel kind, API, process, build, and channel flags. The recorder reactor routes
the connection after Hello.

Asio behavior was verified for Linux abstract endpoints, seqpacket truncation,
concurrent synchronous sends, `MSG_NOSIGNAL`, `SO_PEERCRED` through
`native_handle()`, cancellation, fork, and shutdown. A narrowly scoped
native-handle helper is permitted for a missing Linux facility; a second socket
backend is not the default fallback. Findings that constrain the implementation:

- Use `asio::local::seq_packet_protocol::socket` only. Its sends add
`MSG_NOSIGNAL`. `asio::posix::stream_descriptor` uses `write`/`writev`, has no
flags, and must not wrap IPC sockets.
- On a closed peer, a `SOCK_SEQPACKET` send returns `EPIPE` without raising
SIGPIPE even without `MSG_NOSIGNAL` (`SOCK_STREAM` does raise it). Keep
`MSG_NOSIGNAL` anyway, because `io_context` does not ignore SIGPIPE on Linux.
- Truncation shows up as `MSG_TRUNC` in the receive out-flags. Receiving with
`MSG_TRUNC` in the in-flags returns the full datagram length.
### 9.2 Cereal serialization and packet model

Cereal Portable Binary Archive is the sole IPC serialization format. Protocol
definitions are ordinary C++ structures with `serialize` functions; there is no
external schema language or generated protocol source. Cereal is integrated as
a pinned header-only dependency. The IPC target includes only portable binary
and explicitly required type adapters, not cereal JSON, XML, or polymorphic
support.

One seqpacket datagram contains one cereal portable-binary archive:

```cpp
enum class ChannelKind : uint16_t
{
	Connection = 1,
	Frame = 2,
	Work = 3,
	Trace = 4,
	Overlay = 5,
	RemoteControl = 7,
	Inspection = 8,
};

struct PacketHeader
{
	uint32_t magic = kPacketMagic;
	uint32_t protocolVersion = kProtocolVersion;
	ChannelKind channel = ChannelKind::Connection;
	uint16_t messageType = 0;
	uint16_t flags = 0;
	uint64_t sequence = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(magic, protocolVersion, channel, messageType, flags, sequence);
	}
};
```

The receiver deserializes and validates `PacketHeader`, dispatches by channel
and message type, then deserializes the registered C++ payload type from the
same archive. A packet must consume the complete datagram.

IPC compatibility is deliberately not supported. The Hello/Welcome handshake
requires both peers to report:

- exactly the same `protocolVersion`
- exactly the same PresentMon build identity

Any mismatch is logged once, rejected, and disconnected before module records
are accepted. There is no backward-compatible decoder, forward-compatible
field skipping, rolling upgrade, or cross-build support. The recorder and injected framework
artifacts are one deployment unit and must come from the same build.

Wire rules:

- A wire-layout or semantic change updates `kProtocolVersion` and rebuilds all
recorder and injected framework artifacts together.
- Payloads are ordinary current-build C++ types; they do not carry independent
schema versions.
- An unknown channel or message type indicates a corrupt packet or a build
identity violation and closes the connection.
- Every connection must send Hello before other records.
- The recorder validates the peer user with `SO_PEERCRED`.

Wire structures use fixed-width integers and fixed-underlying-type enums. They
do not serialize pointers, native handles as typed objects, `bool`, `size_t`,
unbounded strings or containers, or architecture-dependent types. Flags use
fixed-width integers.

Cereal binary decoding is positional and can allocate from malicious container
lengths. Hot-path event payloads therefore contain only fixed-size fields and
fixed-capacity arrays with explicit counts. Genuinely variable control data
uses bounded wrapper types whose `load` function validates length before
allocation. Every channel imposes a maximum datagram size, catches cereal
exceptions at the transport boundary, and performs semantic range validation
after decoding.

injected framework serialization uses reusable fixed-capacity buffers. It must not use
`std::ostringstream` or allocate in steady-state present and swap hooks.

### 9.3 Backpressure

The client transport supports bounded delivery classes:

- `ImmediateLossy`: serialize to a fixed thread-local buffer and synchronously
attempt one non-blocking datagram send. Used for present, display timing, and
lifecycle events.
- `BatchedLossy`: append to a bounded per-producer batch and flush at capacity
or a natural API boundary. Used for work submission and association events.
- `SharedRing`: use a bounded memfd-backed ring for event rates at which socket
serialization and one send per event would materially perturb the workload.
Used for future draw-call or dispatch-call tracing.

Event streams are lossy by design:

- Client sends use non-blocking operations.
- `EAGAIN` increments a per-stream dropped-event counter.
- A Dropped record reports accumulated loss when the connection becomes
writable again.
- Repeated failures are rate-limited in the injected framework log.
- Hot paths perform no allocation after connection initialization.
- Queues and batches are bounded; adding an Asio worker must never create an
unbounded operation queue.

Control state is not treated as an event queue. It is a full state snapshot
with a monotonically increasing generation. The recorder retains and retries the
newest unsent snapshot until accepted; the injected framework stores the newest control
inbox generation for consumption at **`BeginFrame`**.

### 9.4 Recorder reactor

`ipc::RecorderReactor` owns:

- the abstract socket listener
- accepted connections
- one standalone Asio `io_context` thread
- asynchronous accept and receive operations
- one serialized asynchronous send operation per connection
- handshake and protocol framing
- writable notifications
- connection routing

Channel-specific code implements an `IChannelHandler` interface. It never owns
or polls sockets directly.

Cross-thread recorder publication posts into the connection's Asio executor using
**`PostQueued`** for recorder-to-framework overlay records (control, series schema,
points, and clear). Each datagram is delivered in order; refused posts trigger
a recorder-side resync (full schema and clear) before points resume. Measurement
history on the Frame channel is never queued on the recorder-to-framework Overlay
connection.

### 9.5 Fork and exit

The runtime registers `pthread_atfork` handlers and uses Asio fork notification
where an `io_context` exists. In a child:

- inherited connections are closed
- inherited Asio operations and worker state are discarded
- connection state returns to lazy, disconnected state
- the next module event reconnects and sends Hello with the child pid
- core-assigned identity counters restart in the new process

At process exit, the runtime quiesces modules before API dispatch state is
destroyed, cancels I/O, and joins any lazy I/O thread before record-handler
state is destroyed. API calls are forbidden from static destructors. Resources that the
application failed to destroy may be intentionally abandoned for the OS rather
than passed to a torn-down driver.

---

## 10. Channel protocols

### 10.1 Standard raw-measurement event framework

Every injected framework module or feature that emits measurements uses
`ipc::RawEventPublisher`. Modules do not call Asio, cereal, `send`, or channel
connection methods directly.

Every measurement datagram serializes three ordered C++ objects:

1. `PacketHeader`, owned by the IPC transport.
2. `RawEventHeader`, common to every raw measurement.
3. The event payload, owned by one measurement module.

```cpp
struct RawEventHeader
{
	uint64_t frameworkInstanceId = 0;
	uint8_t graphicsApi = 0;
	uint8_t reserved0 = 0;
	uint16_t reserved1 = 0;
	uint32_t pid = 0;
	uint32_t tid = 0;
	uint64_t producerSequence = 0;
	int64_t observationNs = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(frameworkInstanceId, graphicsApi, reserved0, reserved1, pid, tid,
				producerSequence, observationNs);
	}
};
```

`graphicsApi` is the stable IPC value for Vulkan, OpenGL, or a future API. The
injected framework maps its native API enum to this value; IPC does not depend on an
API core. `producerSequence` is monotonic for one producer and does not impose a
global lock or total ordering across application threads.

Each raw event is an ordinary C++payload plus a C++ traits specialization:

```cpp
struct PresentObserved
{
	uint64_t surfaceId = 0;
	uint64_t serial = 0;
	int64_t callStartNs = 0;
	int64_t callEndNs = 0;
	int64_t nativeResult = 0;
	uint8_t succeeded = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(surfaceId, serial, callStartNs, callEndNs, nativeResult,
				succeeded);
	}
};

template <>
struct RawEventTraits<PresentObserved>
{
	static constexpr ChannelKind channel = ChannelKind::Frame;
	static constexpr uint16_t messageType = 0x0104;
	static constexpr DeliveryClass delivery = DeliveryClass::ImmediateLossy;
};
```

The publication API fills common packet metadata, selects the shared channel,
serializes with cereal, applies the declared delivery policy, updates sequence
and loss accounting, and reports transport failures according to one policy:

```cpp
const EmitResult result = services.RawEvents().Emit(event);
```

`RawEventPublisher` supplies or records:

- injected framework instance identity
- graphics API
- process and producer thread identity
- channel and stable message type in `PacketHeader`
- per-producer sequence in `RawEventHeader`
- monotonic observation timestamp in `RawEventHeader`; a payload may also carry
a more precise source timestamp or another clock domain
- emitted, batched, and dropped event counts

Correlation fields specific to a domain remain in the typed payload. Examples
include surface id and present serial, queue and submission id, command-buffer
id, work id, and clock-domain calibration id.

Modules reserve stable message type ranges but never implement recorder dispatch.
The recorder registers one typed decoder and handler for each supported
`RawEventTraits` definition. Registration converts cereal payloads into
Measurement-owned internal events. A message type that no channel handler
declares is a protocol/build error and closes the connection without exposing
serialization details to providers.

A type can also be declared without a handler (`RawEventDispatcher::Declare<T>()`,
or `ipc::RegisterRecordDeclaration<T>()` for the channel of `T`, which every
channel handler applies when it is constructed). While no live handler takes a
declared type, its records are decoded, counted as undelivered, and dropped.
The count is kept per declared message type (`RawEventDispatcher::UndeliveredByType()`).
The segment IPC summary reports the interval growth as `undelivered_records` (total)
and `undelivered_by_type` (object keyed by hex message type, nonzero entries only).
These fields are informational and do not raise the summary's warning level, since
records that arrive before a consumer binds are expected.
A live handler always takes precedence over a declaration, whatever the order
of registration. This keeps a module's records from closing the connection
before its recorder consumer binds.

The framework supports the following initial measurement classes:

- context, device, and surface lifecycle
- present call timing
- display timing and clock calibration
- queue and work submission
- command-buffer and work association
- future batched draw and dispatch observations

This framework is the only supported path for injected framework measurement data. A feature
must not create a private measurement socket or protocol.

### 10.2 Frame channel

Present and display-time modules share one Frame channel because their events
must be correlated and have the same lifetime and recorder destination. They remain
independent streams with non-overlapping message type ranges.

| Range | Owner | Messages |
|---|---|---|
| `0x00xx` | transport | Hello, Welcome, Dropped |
| `0x01xx` | present | ContextObserved, SurfaceObserved, SurfaceDestroyed, PresentObserved |
| `0x02xx` | display timing | DisplayTiming, ClockCalibration |

Raw present events include API, context id, surface id, serial, thread id,
native handle debugging metadata, downstream timing, and native result.

Display timing events include surface id, present serial, raw timestamps, and
the timestamp domain. The recorder converts time domains and joins events by
connection identity, surface id, and serial.

### 10.3 Work and Trace channels

Work submission and association events use the same raw-event framework but a
separate Work connection with `BatchedLossy` delivery. This prevents work-event
pressure from delaying frame events while preserving correlation through stable
ids and timestamps.

Future draw-call or dispatch-call tracing uses a Trace channel and
`SharedRing`. The Asio seqpacket connection negotiates the ring, transfers the
memfd with `SCM_RIGHTS`, carries loss and lifecycle records, and provides
coalesced notification. Individual draw calls are not sent as individual
socket datagrams.

### 10.4 Overlay channel

Overlay control and series data share one Overlay connection. The module
registers **`SetRecordHandler`** decoders at install and connects lazily on first
use; recorder packets are processed on the injected framework I/O thread **independently of
presents** (series points can arrive between presents).

| Message | Type | Role |
|---|---|---|
| Control | `0x0501` | Targeting, visibility, store generation |
| Series schema | `0x0505` | Declares each series id, token, scalar kind, readout vs graph role, poll period |
| Series points | `0x0506` | Batch of `(seriesId, timestampNs, value)` samples already computed on the recorder |
| Series clear | `0x0507` | Drop one series or all series (`kSeriesClearAll`) |

**Control** carries target state and visibility.
**Series** records carry every value the panel shows, already measured and
processed by `presentmon` via **`QueryEngine`** and **`OverlayRecorder`** (see
[section 12.2](#122-overlay-data-authority)). Readouts use the newest point per
series; graphs append points into **`SeriesStore`** buffers capped by the
graph window in **milliseconds** (currently 5000). The overlay derives plot
axis bounds from the retained window for drawing only; it never recomputes recorder
statistics.

Recorder publication uses **`PostQueued`** (ordered datagrams). The overlay consumes
control in **`BeginFrame`** and reads series buffers when rendering readouts and
plots. A refused post or connect triggers a recorder resync (**Control**, schema,
clear all) before points resume.

The injected framework never sends measurements or statistics to the recorder on this channel.
Inspection answers describe overlay state, not measured data. Measured data
leaves the injected framework only through `RawEventPublisher` on the Frame channel.

If batched series points become too large for seqpacket, a future revision may
move the data plane to a memfd region with `SCM_RIGHTS`; the socket would remain
control and lifetime. That split is a policy choice, not a transport constraint.

---

## 11. Measurement modules

### 11.1 Present measurement

The Vulkan present adapter (`VulkanPresentAdapter`) translates its native context,
surface, and present calls into `PresentProto.h` payloads and emits them itself.
The quiesce gate and the one-time first-present log live in the adapter. No
OpenGL composition root exists yet; a future one would need its own copy of the
gate.

It publishes the following through `RawEventPublisher`:

- ContextObserved (device observation event)
- SurfaceObserved
- SurfaceDestroyed
- one PresentObserved record per presented surface

The module performs no interval derivation. Recorder-side Measurement converts raw
timestamps into streams and computes frame-related values.

The current `VulkanPresentRecorderProvider` becomes an API-neutral present provider.
Its catalog should expose the presenting API through a runtime or equivalent
stream so Vulkan and OpenGL captures remain distinguishable.

### 11.2 Display timing

Display timing consists of:

1. an API-neutral recorder protocol and provider
2. a small neutral injected coordinator, if shared behavior is useful
3. one API adapter per supported API

The Vulkan adapter uses edit builders to request the needed extensions,
features, swapchain options, and present-chain data. It emits raw timing and
clock-calibration records. Conversion, correlation, and display-time metrics
remain in `presentmon`.

The adapter retains all Vulkan handles and timing-query state inside the native
feature. The shared recorder protocol needs only the stable `SurfaceId`.
Timing and calibration payloads are ordinary C++ event types emitted through
`RawEventPublisher`; the adapter does not own serialization or a connection.

The implementation must account for applications that already use the same
timing or present-id extension. The adapter must preserve application behavior,
reuse compatible application-provided chain entries, and not consume query
results expected by the application.

The exact extension names, structures, timestamp domains, and interaction rules
must be confirmed against the Vulkan SDK version selected for implementation.

An OpenGL display-timing adapter may later use GLX OML synchronization APIs
where available, while retaining the same recorder protocol.

---

## 12. Overlay architecture

The overlay is divided into API-neutral and API-specific parts.

`ovl::OverlaySession` owns:

- overlay channel client (`SetRecordHandler` on Control, SeriesSchema,
  SeriesPoints, and SeriesClear)
- targeting and visibility
- `SeriesStore` (recorder-computed series buffers for readouts and graphs)
- the `ui::UiStore`
- the retained overlay component root
- per-surface transient presentation state (rendering resources, not data)

Record handlers update `SeriesStore` and the control inbox on the I/O thread;
recorder visibility is applied to the store at `BeginFrame`. One
immutable store snapshot drives a complete frame. Retained components read
series frames from the store, render through the ImGui backend, and emit ImGui
draw data, semantic inspection nodes, and stable ImGui Test Engine item IDs.
Product overlay code does not issue direct ImGui calls outside approved UI
backend adapters.

API renderers consume that draw data:

- The Vulkan renderer reuses the current `DeviceOverlay` and
`SwapchainOverlay` design.
- The OpenGL renderer draws into the current back buffer before the real swap.

Each renderer is owned by an API-specific native feature. The native feature
receives retainable device, context, swapchain, drawable, or surface state from
its API core and associates those resources with a core-assigned `SurfaceId`.
`OverlaySession` never receives native handles and cannot invoke Vulkan or
OpenGL.

The overlay's role is display, not data generation. It has no measurement,
averaging, or statistics code, and no standalone mode. Section 12.2 defines
the data authority rules.

The complete state, inspection, pixel-capture, structured-log, LLM snapshot,
and test-automation model is defined by
[LLM and test accessibility and integration](LLM_AND_TEST_ACCESSIBILITY.md).
ImGui Test Engine is the primary UI automation system; retained components
augment it with stable identity and state correlation rather than replacing it.

### 12.1 Future OpenGL renderer state

When implemented, the OpenGL renderer must restore all state it changes.
Core-profile OpenGL cannot rely on `glPushAttrib`. At minimum, save and restore:

- current program
- vertex array
- array and element buffers
- active texture and texture binding
- blend enable and blend functions
- scissor enable and box
- viewport
- framebuffer binding
- sRGB state

Resources are held per GL share group. Shader variants are expected for the
minimum supported desktop GL and GLES profiles.

### 12.2 Overlay data authority

The overlay displays data. It does not generate data. These rules are
normative for every overlay implementation, API renderer, and component.

1. **The recorder is the sole source of displayed values.** Every value shown by
   a readout, plot, label, or table is measured by Measurement providers in
   `presentmon`, averaged or otherwise statistically processed by the
   Aggregation layer, and delivered over the Overlay channel. This includes
   frame time and FPS, whose source is the same present stream that produces
   the exported CSV, so the overlay and the CSV share one definition and one
   processing path.
2. **The overlay never displays a value it measured itself.** The overlay
   module takes no timestamps, durations, counters, or sensor readings for
   display. Its per-surface state (section 12) is rendering state, never
   metric state.
3. **The overlay performs no statistical or derived processing.** Mean,
   median, min, max, percentile, rate, ratio, smoothing, windowing, unit
   conversion between metrics, and plot axis range are all computed in
   `presentmon`, in the Aggregation layer. The overlay only receives their
   results.
4. **Permitted overlay work is presentation only:**
   - formatting a received value to the metric's declared precision and units
   - retaining a bounded time window of received series points so a plot can be
     drawn (currently 5000 milliseconds; samples exactly as received, never
     summarized)
   - mapping retained samples linearly onto the plot pixel area using axis bounds
     derived from that window for drawing only
   - layout, style, and visibility from the UI store
5. **A value that has not arrived is not shown.** Before the first recorder
   record, after a metric is reported invalid, and whenever the Overlay
   channel is pending, failed, or closed, a readout shows `NA` (or the whole
   panel stays hidden, as for a failed or closed channel). The overlay never
   falls back to a locally produced substitute.
6. **No standalone mode.** `PMON_MODULES` names `overlay` only when
   `presentmon --overlay` set it, and the overlay draws only while the recorder
   has selected its process as the locked presenter. An overlay composed without a configured recorder
   channel keeps its panel hidden.
7. **Detection stays in the injected framework; processing stays in the recorder.** The injected framework
   emits raw present, surface, and context facts through `RawEventPublisher`.
   The recorder correlates, converts, averages, and aggregates them (non-goals,
   section 2).
8. **Inspection reflects the same rule.** Overlay inspection reports what was
   received and rendered. Statistics about metrics come from the recorder dump.
   The overlay inspection sections never compute a statistic that the recorder
   did not supply (see the companion accessibility document, section 8).

The recorder-side pipeline that satisfies these rules (`QueryEngine` and
`ChainRouter` in Aggregation, publication by `OverlayRecorder`) is
specified in the
[measurement architecture](MEASUREMENT_AND_METRICS_ARCHITECTURE.md#overlay-display-data).

---

## 13. Vulkan API core

The existing Vulkan layer remains a standard loader layer with the same
manifest and exported loader entry points.

The refactored core owns:

- instance, physical-device, device, queue, and swapchain routing
- generated downstream dispatch tables
- an explicit intercept table
- native feature subscriptions
- feature fan-out
- core-assigned surface and present identities
- edit builders
- downstream-only timing
- layer logging

The core must not include IPC protocols, Measurement, or Overlay.

---

## 14. Future OpenGL API core

This section defines a future adapter seam, not an initial implementation
requirement. The OpenGL injected framework will be a separate preloaded shared object and must
not export or interpose Vulkan symbols.

Initial interception surface:

- `glXSwapBuffers`
- `eglSwapBuffers`
- `eglSwapBuffersWithDamageKHR`
- `eglSwapBuffersWithDamageEXT`
- `glXGetProcAddress`
- `glXGetProcAddressARB`
- `eglGetProcAddress`
- GLX and EGL make-current calls
- GLX and EGL context destruction
- GLX drawable and EGL surface destruction
- `dlsym`, where required to cover applications that resolve symbols directly
from a libGL handle

Downstream resolution uses `RTLD_NEXT` and must remain compatible with GLVND.
Interposing `dlsym` is a high-risk implementation detail and requires targeted
tests against the supported glibc range.

The core tracks:

- current context and surface per thread
- context share groups
- GLX drawable or EGL surface identity
- surface dimensions
- context, surface, and present state for the present adapter

The library remains inert until the first successful make-current call. It
must not start threads or connect IPC merely because it was preloaded into
Steam, a shell wrapper, a reaper, or a helper process.

Expected coverage:

- native desktop OpenGL applications
- EGL and GLES applications
- WineD3D applications using OpenGL
- native OpenGL titles under Wine

DXVK and vkd3d remain Vulkan injected framework workloads.

---

## 15. Recorder architecture

### 15.1 Decomposing the recorder capture listener

The current responsibilities move as follows:

| Current responsibility | New owner |
|---|---|
| Listener, accept, poll, recv, disconnect | `ipc::RecorderReactor` |
| Frame wire decoding | `msr::present::FrameChannelHandler` |
| Presenter pid selection and comm denylist | `msr::present::PresenterArbiter` |
| Present event to stream conversion | API-neutral present provider |
| Vulkan environment construction | `vlay::ses::LoaderEnvironmentEdits` (section 6.2), applied through `ses::inj::EnvironmentBuilder` |
| Logging environment construction | `ses::inj::FrameworkLogEdits`, applied once by Session |

`StreamCoordinator::CreateWithCoreProviders` accepts an API-neutral present
source rather than the recorder capture listener.

### 15.2 Presenter and API arbitration

Because `--graphics-api auto` injects both injected frameworks, arbitration is required before
the OpenGL injected framework ships.

Arbitration has two independent decisions.

**Workload pid selection**

- Direct mode selects the first eligible ContextObserved event.
- Steam daemon mode ignores activation for locking and selects the first
qualifying Present.
- Existing helper-process comm denylisting remains recorder-side.

**Graphics API selection for the pid**

- If only one API presents, select it.
- If same-thread intervals show a Vulkan present nested inside a GL swap, treat
the workload as GL-over-Vulkan and select the outer OpenGL API.
- If APIs present sequentially rather than nested, select the first qualifying
API. Re-evaluate after all selected-API surfaces are destroyed and another API
continues presenting.
- Drop unselected frame events for that pid and expose debug counters.
- Send overlay presenter state only to the selected API connection.

An inner Vulkan event can arrive before the outer GL swap event that proves
nesting. The arbiter therefore holds a small startup window per pid and API.
The exact event count and duration are tuning parameters, initially proposed as
three presents or 250 ms. Unit tests must define behavior before these values
are finalized.

---

## 16. Session and injection selection

Session owns type-erased injection methods:

```cpp
class IInjectionMethod
{
public:
	virtual ~IInjectionMethod() = default;
	[[nodiscard]] virtual ipc::GraphicsApi Api() const = 0;
	// Subdirectory under the exe directory holding this API's runtime (for example "vklayer").
	[[nodiscard]] virtual std::string DefaultRuntimeSubdir() const = 0;
	[[nodiscard]] virtual std::optional<std::string> Validate(const InjectionContext& context) const = 0;
	// True when this API can run the named module; false produces a warning in every mode.
	[[nodiscard]] virtual bool ImplementsModule(const std::string& module) const = 0;
	virtual void AppendEnvironment(const InjectionContext& context, EnvironmentBuilder& environment) const = 0;
};
```

`InjectionContext` carries the resolved `runtimeDirectory` for one method. Session
resolves it per method: `--framework-path` when given, otherwise the method's
`DefaultRuntimeSubdir()` under the executable directory.
`SelectInjectionMethods` applies the policy in section 16.1 and returns the
selected methods plus warnings for `Commands.cpp` to log.

The Vulkan method (`vlay::ses::LoaderEnvironmentEdits`) configures:

- `VK_LAYER_PATH`
- `VK_ADD_LAYER_PATH`
- `VK_INSTANCE_LAYERS`
- required library search paths (`LD_LIBRARY_PATH`)

A future OpenGL method prepends the OpenGL injected framework to `LD_PRELOAD`. Mixed 32-bit and 64-bit
support should use `$LIB` or an equivalent launcher-safe mechanism.

Each method appends `ifr::EnvironmentEdit` values (`Set` or `PrependPath`) to one
`ses::inj::EnvironmentBuilder`. The builder applies them in order and emits the final
child environment, so two methods that touch the same variable compose.

Session writes common environment once, through the same builder:

- `PMON_IPC_SOCKET`
- `PMON_MODULES`
- injected framework log destination, level, and format (`ses::inj::FrameworkLogEdits`)

### 16.1 CLI policy

The CLI exposes:

```text
--graphics-api auto|vulkan|opengl
```

The default is `auto`.

- `auto` injects every installed and validated method.
- Before OpenGL support is installed, `auto` behaves exactly like `vulkan`.
- A method that fails validation under `auto` is a warning and is dropped. Capture
continues with the remaining methods. If none remains, the capture fails with the
collected reasons.
- A method that fails validation for an explicitly requested API is a hard error
(exit 1).
- `opengl` is not installed yet: requesting it exits 2 with "not installed"; an unknown
token exits 2.
- Session warns when an enabled module is not implemented for a selected API. This
warning is the same in every mode and does not stop capture.

Injection selection occurs at process launch. It is not changed for a running
process.

Preload order relative to Steam overlay, MangoHud, and other interposers affects
which work is inside the measured interval. The chosen order and its semantics
must be documented and tested.

---

## 17. Packaging and platform requirements

- Build both 64-bit and 32-bit injected framework artifacts for games of either architecture.
- Install a Vulkan manifest for each supported architecture as required by the
loader.
- Ensure injected framework paths are visible inside Steam pressure-vessel containers.
- Keep abstract socket access compatible with the container network namespace.
- Validate peer uid because abstract sockets are reachable by other processes
in that namespace.
- Do not require root or filesystem socket nodes.

---

## 18. Error and performance policy

Captured-process policy:

- Never block a game thread on IPC.
- Never retry in a tight loop.
- Do not throw across an API boundary.
- Catch module exceptions at the registry boundary.
- Disable only the failing module or surface when possible.
- Rate-limit repeated logs.
- Do not allocate in steady-state present or swap hooks.
- Do not hold global runtime locks across downstream API calls.

Recorder policy:

- Treat malformed or incompatible records as connection-local failures.
- Count dropped, unknown, and rejected records.
- Keep control state recoverable after transient backpressure.
- Keep Measurement processing outside the IPC reactor thread when it can block
or perform substantial work.

---

## 19. Migration plan

Each phase should leave the tree buildable and preserve current Vulkan capture
behavior unless explicitly stated.

### Phase 0: Correctness prerequisites

- Make present event sends non-blocking.
- Add dropped-event counters and rate-limited reporting.
- Add fork handling.
- Validate accepted peer credentials.
- Prototype standalone Asio local seqpacket behavior for abstract endpoints,
truncation, concurrent synchronous send, peer credentials, cancellation,
fork, and shutdown.
- Measure the injected framework binary-size, descriptor, allocation, and hot-send cost
against direct POSIX calls.
- Add focused transport tests.

Phase 0 outcome (as built):

- `util::sys::LossySeqpacketClient` (CommonUtilities) is the injected framework send path. It is
lock-free on the hot path and connects once per fork generation
(`util::sys::CurrentForkGeneration`). Backpressure counts as a drop and is
reported later in a `Dropped` record. It never logs; owners turn its events
into structured log events.
- The recorder checks `SO_PEERCRED` uid on accept (`SeqpacketListenerOptions`) and
keeps per-recorder stats (`CaptureHostStats`, `OverlayChannelStats`), including a
backlog gauge of records still unread in layer sockets.
- Visibility: stable event codes (`util::diag` EventCodes), JSONL recorder and layer
logs (`--log PATH --log-format jsonl` and the corresponding layer options), and
the stable segment-end `segment.ipc` recorder event.
`scripts/compare-captures.py A B --recorder-log PATH` reads the final
`segment.ipc` event and fails on drops, Frame gaps, a recorder backlog, or rejected
peers.
- `PMON_TEST_IPC_STALL_MS` stalls recorder ingest per record. Under a 50 ms stall
PresentBench2 frame rate is unchanged, which shows the sends do not block. In
that run the drop reports stay queued behind the backlog, so the backlog gauge,
not `layer_reported_drops`, is the signal that drops happened.

### Phase 1: Vulkan hook mechanics

- Introduce generated downstream dispatch tables.
- Introduce explicit intercept metadata.
- Add feature hook subscriptions.
- Replace per-hook registry methods with generic fan-out.
- Add stable context, surface, and present identities.
- Introduce edit builders.
- Port existing present and overlay features without behavior changes.

Phase 1 outcome (as built):

- Downstream dispatch uses `VkuInstanceDispatchTable` and
`VkuDeviceDispatchTable` from Vulkan-Utility-Libraries. That library and
Vulkan-Headers are both pinned to `vulkan-sdk-1.4.341.0` through FetchContent,
headers only. The whole build compiles against the pinned headers, and only the
loader library comes from the system. The pin is needed because CI's
ubuntu-24.04 ships 1.3.275 headers. Resolves 22.1 item 1.
- `src/InterceptTable.cpp` holds the core's constexpr intercept rows: entry
point, detour, scope, `coreRequired`, and the hooks that need the row. Observed device commands need no row here: an adapter's `hooks.Before`/`After` subscription makes the registry own one (section 7.6). The
resolvers return a detour when a row is core-required or a feature subscribed
one of its hooks. Otherwise they return the downstream pointer. For every
non-global row, both resolvers also require downstream to expose the entry
point. `vkGetDeviceProcAddr` asks the device and `vkGetInstanceProcAddr` asks
the instance, so an instance without swapchain support never receives a present
detour. Core-required rows are the proc-address resolvers, instance
create/destroy, physical-device enumeration (including both device-group
variants, so `vkCreateDevice` always finds the parent instance), and device
create/destroy.
Queue and swapchain rows depend on the present hooks because surface identity
backs present serials.
- `IVulkanAdapter::Subscribe(HookSet&)` declares hooks by member-function
pointer (`hooks.Subscribe<&IVulkanAdapter::LifecycleDeviceCreated>()`). Subscribing
`&Derived::Method` is a compile error. `AdapterRegistry` has one templated
fan-out (`ForEachSubscriber`, `Dispatch`) that isolates exceptions.
Creation, edit, and before hooks run in registration order. Teardown and after
hooks run in reverse.
- `CoreState` assigns `ContextId` per device and `SurfaceId` per swapchain.
Both are monotonic and never reused, even when the driver reuses a handle
value. Each surface also gets 1-based present serials (`PresentContext::TargetAt`).
- Edit builders: `DeviceCreateEdit::RequireExtension` deduplicates requests and
refuses extensions the device does not expose. `SwapchainCreateEdit::AddUsage`
is checked against surface `supportedUsageFlags`. `PresentContext` provides
`ChainPresentInfo<T>` and `ReplaceWaitSemaphores`. `ChainPresentInfo<T>`
copies only the structure itself. Any array it points to must come from
`AllocateChainArray<T>`, which the context owns until the downstream present
returns. A refused request is logged as a conflict and is never applied.
Present-chain requests are logged when their pattern changes, not on every
frame. `DeviceCreateEdit::ChainAdapter<T>` is not built yet because nothing
uses it.
- A device destroyed with live swapchains retires them first. Features get
`LifecycleSwapchainDestroying` before `LifecycleDeviceDestroying`, and the core logs
`surface.destroyed` with `leaked: true`. A feature that throws stays
subscribed, so its teardown hooks still run. Its exceptions are counted per
hook and logged on the 1st, 2nd, 4th, and later power-of-two occurrences.
- Visibility: `framework.describe` is logged at debug level at composition and at each device
creation, so it stays out of an info-level framework log. Identity events are `ctx.observed`/`ctx.destroyed` and
`surface.observed`/`surface.destroyed`, plus `present.observed` at trace level.
Edits log `edit.applied` and `edit.conflict`.
The goldens are per entry point (`tests/unit/golden/intercepts/`) and per hook (`tests/unit/golden/hooks/`), plus the
composition golden (`tests/unit/golden/vulkan_compositions.json`). Rewrite them with `PMON_UPDATE_GOLDEN=1`.
- Adding a hook touches three places: `IVulkanAdapter` (declaration and no-op
default), one file under `src/detours/` (globbed by CMake), and a declaration
plus row in `InterceptTable.cpp`. The golden snapshot changes with it. This
was checked with a throwaway `vkQueueSubmit` hook, which added 7 lines to
existing files plus a 32-line detour file.
- Present measurement subscribes `LifecycleDeviceCreated`, `LifecycleDeviceDestroying`, and the generic
`After<vkQueuePresentKHR>` observer (the form that replaced the former `AfterPresent` hook). Without the overlay,
`MutatePresentAugment` and the swapchain edit and lifecycle hooks have no subscribers. The overlay reuses the core's device
dispatch table instead of resolving its own.

### Phase 2: Shared IPC

- Add pinned standalone Asio and cereal dependencies with only the required
header-only features enabled.
- Add the common Asio seqpacket connection, client channels, and RecorderReactor.
- Add cereal Portable Binary packet types, bounded archive helpers, and typed
recorder decoders.
- Add `RawEventPublisher`, `RawEventTraits`, delivery classes, and common loss
accounting.
- Port frame and overlay protocols to the common transport.
- Port present measurement first and remove its direct socket and serialization
code.
- Use one recorder listener and `PMON_IPC_SOCKET`.
- Split recorder capture listener responsibilities.
- Replace Vulkan-specific StreamCoordinator input with a neutral present
source.
- Establish one protocol version and an exact build-identity handshake. Do not
retain compatibility with the prototype records.

Phase 2 outcome (as built):

- `PresentMon/libs/Ipc` (`pmon_ipc`, `pmon::lin::ipc`) holds the wire format
(`PacketHeader`, Hello/Welcome with `kProtocolVersion` and an exact
`BuildIdentity` hash, `DroppedReport`), bounded cereal helpers with
full-datagram consumption, the injected framework-side `ClientRuntime`, the recorder
`RecorderReactor`, and the RemoteControl and Inspection channels. Asio stays behind
`src/AsioSupport.h`. The `check-lib-include-boundaries.sh` Ipc rule keeps
Measurement, Overlay, Session, Reporting, Vulkan, spdlog, and nlohmann out.
- `ClientRuntime` sends and connects without blocking. A full socket counts a
drop per stream, and a `Dropped` record reports it once the socket accepts
data. Connect, rejection, and peer loss are final for a fork generation. A
child reconnects with its own pid on first use. Every IPC socket on both ends
is close-on-exec from creation (the recorder accepts with `accept4(SOCK_CLOEXEC)`),
so an exec'd child never holds a listener or connection. A forked child that
never execs closes its inherited IPC sockets in the `pthread_atfork` child
handler, so the recorder sees the disconnect as soon as the parent closes its connection. The
recorder keys each connection (presenter lock, overlay target, ingest) on the
`SO_PEERCRED` pid; the pid claimed in Hello is kept only as `hello_pid` for
debugging, because it is pid-namespace local. An I/O thread starts only for
channels with recorder-to-framework record handlers (overlay control and series). The
runtime never logs; its owner turns events into log lines.
- Delivery classes: present records are `ImmediateLossy`, the recorder pushes
overlay state with `PostQueued` (ordered control and series datagrams), and
`BatchedLossy` is implemented. `SharedRing` is declared, and a static assert
rejects it until something uses it. Overlay series use `PostQueued`.
- One listener per capture (`ses::SessionIpcListener`, advertised as
`PMON_IPC_SOCKET`) routes each connection after Hello to the Frame
(`msr::present::FrameChannelHandler`), Overlay
(`ovl::OverlayChannelHandler`), or Inspection handler. Handler
callbacks run on the I/O thread, never under the reactor lock.
`PresenterArbiter` picks the presenter. In direct mode, the first context
report locks, and every producer's presents are still ingested, as before
Phase 2. In `--steam` mode, the first nonzero-swapchain present from a
non-helper comm locks, and only that pid is ingested. `StreamCoordinator`
takes the neutral `IPresentSource`. The Vulkan method implements
`ses::inj::IInjectionMethod`, selected by `--graphics-api auto|vulkan`; `opengl` exits 2
with "not installed".
- Visibility:
  - `--log stderr|PATH|off` and `--log-format text|jsonl` control recorder logging.
  The recorder has no log-format environment fallback. Layer destination, level,
  and format are passed separately to each injected framework.
  - Every completed segment emits `segment.ipc` with rejection, loss, Frame-gap,
  backlog, per-pid ingest, and Overlay-send counters accumulated since the
  previous segment (or workload start).
  - The snapshot capability (`--enable-snapshot`, or implied by `--agent-mode`)
  composes inspection with pixel capture (composed only, token
  `inspection-composed`, unless `--agent-mode` selects the full `inspection`
  token), opens
  `@pmon/remote/<pid>/<salt>` on a second `RecorderReactor`. No discovery file
  is written; clients find the socket by scanning `/proc/net/unix`.
  - `presentmon snapshot --outname NAME` requests only the
  composed image (`composed.png`, no manifest). `presentmon dump` (agent mode
  only) requests the flagged sections. Requests are audited as `remote.request`
  and `remote.snapshot`.
- Measured with the recorder log:
  - A PresentBench2 capture shows one Frame and, when selected, one Overlay
  and one Inspection connection per injected framework, all accepted.
  - Under `PMON_TEST_IPC_STALL_MS=20` with an unpaced PresentBench2, the injected framework
  showed 27801 dropped Frame records (20478 reported, 7323 still pending).
  The recorder showed `layer_reported_drops` 20478 and `sequence_gaps` 20478, and
  the segment-end `segment.ipc` event reported 41156 for both counters. Only data records
  carry sequences, stamped right before the send attempt (after any fork
  reset); drop reports are retried, so they are
  marked unsequenced and a refused retry neither leaves a gap nor counts as
  loss. Trailing loss shows as gaps once the next record arrives. Concurrent
  injected framework senders can still reorder packets; a late packet fills the hole it left
  instead of counting as a gap (`sequence_reordered` counts it).
  - A layer built with another identity is refused on every channel
  (`rejected_build` 2). It is logged once as `ipc.hello.rejected`, and the
  capture fails with a cause naming the build mismatch.
  - The two-presenter integration case verifies that both pids share one
  listener, with one Frame and one Overlay connection each.

### Phase 3: Injected framework

- Add `pmon_injected_framework`.
- Move present measurement to a publisher plus per-API adapter.
- Split Overlay into OverlaySession and the existing Vulkan renderer.
- Drive module selection from the composition table and
`PMON_MODULES`.

Phase 3 outcome (as built):

- `PresentMon/libs/InjectedFramework` (`pmon_injected_framework`,
`pmon::lin::ifr`) owns `FrameworkConfig` (parsed from `PMON_MODULES` and `PMON_FRAMEWORK_*`),
`ModuleServices` (`RawEvents()`, `Control(kind)`, `Inspection()`), identity
allocation (moved out of vlay), and fork and exit quiescing. The original
design routed present data through normalized observation contracts and a sink
fan-out; those were later removed in favor of per-component adapters (see
section 7.1). Present measurement is `msr::present::vk::VulkanPresentAdapter`.
- The composition root is a static module table (`present`, `overlay`,
`inspection`, in hook order) selected by `PMON_MODULES`, which Session
writes once. `inspection-composed` is the composed-only variant of
`inspection`: it is installed only when `inspection` is not requested, and it
subscribes `MutatePresentComposed` alone. `framework.describe` lists every module
with `enabled` / `implemented`, composed features, the
per-hook subscribers, and warnings for unknown or unimplemented modules.
- `PresentMon/libs/Overlay/module/ui` (`pmon_ui`, `pmon::lin::ui`) has the typed `UiStore`
(`SetOverlayVisible` recorder control and atomic generations), style tokens,
retained components, the ImGui backend adapter with `SemanticNodeWriter`,
bounded `GraphBuffer`s, and the
`ITestAutomationAdapter` seam with stable item ids. The boundary check allows
`imgui.h` only in `libs/Overlay/module/ui/src/backend/` and the Vulkan renderer
(`libs/Overlay/module/vulkan/`). ImGui Test
Engine is not a dependency.
- Overlay is split into the API-neutral `ovl::OverlaySession` (store replica,
`SeriesStore`, record-handler consumption, component root) and
`ovl::vk::VulkanOverlayAdapter`, which keeps the
`DeviceOverlay`/`SwapchainOverlay` renderer keyed by `SurfaceId`.
- `PresentMon/libs/Inspection` (`pmon::lin::insp`) has two targets.
`pmon_injected_module_inspection_vulkan` (in the layer) is the `inspection` module: it copies
the target image at the new `MutatePresentTargetComplete` stage, the overlay-only image
from a transparent offscreen target that augmenting features draw into
(`MutatePresentRenderAugmentation`), and the composed image at `MutatePresentComposed`. Copies chain
on the present's wait semaphores, at most two captures are in flight per
device, and staging buffers and offscreen targets are reused after the first
capture. A later present polls the capture fence and hands the capture to a
readback thread, which fills a sealed memfd and sends it with `SCM_RIGHTS`.
The application thread never waits on the GPU or copies pixels.
`TRANSFER_SRC` is added to swapchains only when the snapshot capability composes
inspection before swapchain creation; protected swapchains
are refused. `pmon_inspection_recorder` (in `presentmon`) maps the memfd (shrink
seal required), converts the four 32-bit layouts to RGBA8, and writes PNGs
with the pinned `stb_image_write`. Boundary rules keep Overlay, Measurement,
Session, Ui, stb, and imgui out of the Vulkan target, and Vulkan and injected framework
headers out of the recorder target.
- `ifr::InspectionPort` arms one recorder request at the next present; a present
without a new request costs atomic loads only (the control inbox generation is
read without its lock). Every module answers for that surface and present
serial, either with its section or with an unavailable reason; a text section
over 60000 bytes is sent as unavailable with its size rather than cut. The
overlay answers only after its frame is known to have reached the present
(undrawn presents and presents from non-presenter injectees answer with a reason), so `ui_tree`,
`rendered`, and the pixels name the same frame. The `inspection` module is not
installed unless the snapshot capability selects it and a recorder socket is configured
(`framework.describe` warns). The recorder waits up to 5 s for all parts.
- Remote control (IPC protocol version 6): `--enable-snapshot` enables the
composed-only inspection module; `--agent-mode` (which implies it) enables the
full `inspection` module with every section. `presentmon snapshot --outname NAME` writes only `<NAME>_composed.png`.
The request carries the directory and the file name prefix separately
(`artifactDir`, `artifactPrefix`); the recorder refuses a prefix with a path separator.
`presentmon dump` (agent mode) requests the flagged sections from one present:
UI tree (JSON only), recorder and overlay metrics, and swapchain, overlay, and
composed surfaces. `--all` requests every section best effort, and
`manifest.json` (schema `pmon.dump`) is written with `--all` or `--manifest`.
`manifest.json` lists `files`, inspection
results, and `partial_failures`, with reasons such as no locked target, an
uncapturable swapchain, captures in flight, or timeout. There is no runtime
agent overlay mutation.
The recorder bounds surface records from the injected framework (extent at most 16384, size at
most 512 MiB, `bytes == rowPitch * height`), accepts an arm only from a
connection the request was posted to, ignores duplicate or unrequested
parts, and ends a request early when the answering injected framework disconnects.
- Measured (PresentBench2 640x400 integration case and 1280x720 live, Wayland
and XCB, `--frame-sleep 8 --vk-mode fifo --gpu-load 50000`):
  - Capture without the snapshot capability shows the `inspection` module disabled and no
  MutatePresentTargetComplete / MutatePresentComposed subscribers.
  - With the snapshot capability and a `snapshot` bundle about every 1.5 s, the first
  build (per-capture allocation and memfd fill on the application thread)
  raised p99 from 15.3 to 23.7 ms: about 3-5 ms of staging and offscreen
  allocation at the armed present, and about 20 ms of memfd fault-in and copy
  at readback. With pooled resources and the readback thread, p99 is
  16.7 ms (PASS). Only the first bundle shows one slow frame (about 23 ms,
  allocation). The retained pool costs about 13 MB of VRAM at 1280x720.
  - Bundles are complete with no partial failures. Node bounds land on
  non-transparent overlay pixels, and `composed - target` is confined to the
  overlay bounds.

### Phase 4: Vulkan display timing

- Implement the Vulkan adapter using edit builders.
- Emit raw timing and calibration records.
- Add recorder correlation and metric processing.
- Test interaction with applications that use the same extensions.

### Deferred phase 5: OpenGL injected framework and auto mode

This phase is intentionally outside the initial implementation. Earlier phases
must preserve its seams but do not build or validate OpenGL artifacts.

- Add GlLayerCore and `shared/GlLayer`.
- Add GLX and EGL interception.
- Add the OpenGL overlay renderer.
- Add an OpenGL `IInjectionMethod` (Session flat sources) and `InjectedFramework/gl/session/`.
- Add presenter and per-pid API arbitration.
- Add per-API overlay targeting.
- Enable OpenGL in the default `auto` mode only after validation passes.

---

## 20. Test and validation plan

### 20.1 Unit tests

- Fake API core tests for feature composition and module lifecycle.
- Tests proving present payloads contain no retainable native objects or API
operations.
- Hook subscription and order tests.
- Exception isolation tests.
- Edit builder deduplication and conflict tests.
- Intercept resolver tests showing unsubscribed hooks return downstream
pointers.
- Asio seqpacket framing, abstract endpoint, and handshake tests.
- Cereal round-trip and fixed golden-packet tests.
- Exact protocol-version and build-identity acceptance tests.
- Protocol-version mismatch, build mismatch, and unknown-message disconnect
tests.
- Malformed archive, oversized datagram, bounded-container, and trailing-data
rejection tests.
- Tests proving modules emit measurements only through `RawEventPublisher`.
- Immediate, batched, queued recorder-send, and shared-ring delivery-policy tests.
- Backpressure and dropped-event accounting tests.
- Fork reconnection tests.
- Asio cancellation and shutdown tests with operations in flight.
- Overlay control inbox, series record handlers, generation replacement,
paused-rendering, and `PostQueued` resync tests.
- Overlay data-authority tests: with presents flowing and no recorder display data,
every readout is `NA` and no plot sample exists; every displayed value and
plot sample equals a recorder-supplied record (no overlay-derived mean, extremum,
rate, or axis range); a failed, closed, or unconfigured Overlay channel keeps
the panel hidden.
- Vulkan presenter selection and helper-process denylisting tests.

The deferred OpenGL phase adds arbitration tests for nested GL-over-Vulkan,
sequential API use, and API reselection after surface destruction.

### 20.2 Integration tests

- Existing Vulkan capture and CSV output.
- Vulkan overlay rendering of recorder-supplied display data, including a check
that displayed frame time and FPS agree with the recorder's own aggregation of the
same present stream.
- Multiple frame streams sharing one Frame channel.
- Present and display-time modules sharing `RawEventPublisher` without sharing
module implementation.
- Work-channel batching without delaying Frame-channel delivery.
- Multiple injected framework connections and processes sharing one recorder listener.
- Direct and Steam daemon launch.
- 32-bit and 64-bit artifact selection.

### 20.3 Live validation

- PresentBench2 Vulkan Wayland and XCB.
- A Proton DXVK workload to confirm Vulkan selection.
- Steam daemon mode with helper processes.
- Vulkan overlay targeting and recorder display data.

The deferred OpenGL phase adds:

- a native GLX workload
- a native EGL workload
- a GL workload forced through Zink to exercise nested arbitration
- a WineD3D workload to confirm OpenGL selection
- overlay targeting during API selection and reselection

Performance validation should compare:

- present-hook CPU time with no optional module subscribed
- cereal serialization and Asio send time versus the current direct record send
- IPC event loss under an intentionally stalled recorder
- injected framework binary-size, first-use allocation, and descriptor-count deltas from Asio
- frame pacing with overlay disabled and enabled
- idle overhead in preloaded non-graphics helper processes

---

## 21. Accepted architectural decisions

1. Overlay control and series share one Overlay connection with separate

   message types (`0x0501` control, `0x0505`-`0x0507` series).
2. Control is recoverable state; series display data is ordered `PostQueued`
   points processed independently of presents.
3. Each injected framework shared object statically links its own runtime instance.
4. Future recorder-side arbitration will resolve processes that load and present

   through both APIs.
5. `--graphics-api auto` is the default. It behaves as Vulkan-only in the

   initial implementation and will inject both available injected frameworks after the
    deferred OpenGL phase. The CLI can eventually force `vulkan` or `opengl`.
6. Present measurement has one API-agnostic publisher and one small adapter per

   API; there is no universal observation or sink interface.
7. A module that retains native objects, creates resources, mutates calls, or

   invokes API functions implements that API's native feature interface.
8. API-native modules may delegate API-independent behavior to a shared

   component, but that component receives no native handles or operations.
9. Raw event detection stays in the injected framework; processing stays in `presentmon`.
   Measurement, averaging, and statistics never run in an injected framework module.
10. Optional native calls are intercepted only when subscribed.
11. Shared API mutations are mediated by core-owned edit builders.
12. Standalone Asio is the unified socket and reactor implementation in both

    `presentmon` and the injected frameworks. Immediate injected framework sends are synchronous and
      non-blocking; channels with recorder-to-framework record handlers share one lazy
      injected framework I/O thread that dispatches to module handlers.
13. Cereal Portable Binary Archive serializes all socket protocol records from

    C++ types. The protocol uses no external schema language.
14. Every injected framework measurement module publishes through `RawEventPublisher`; a

    module does not own a measurement socket, archive, or recorder decoder.
15. Immediate, batched, queued recorder-send, and shared-ring delivery are explicit

    framework policies rather than module-specific transport implementations.
16. IPC supports only an exact protocol-version and build-identity match.

    Backward compatibility, forward compatibility, rolling upgrades, and
      cross-build communication are explicitly unsupported.
17. The initial implementation is Vulkan-only. OpenGL seams are designed now,

    while OpenGL interception and rendering are deferred.
18. UI state, retained components, semantic inspection, LLM access, and test
    automation follow the companion accessibility design. ImGui Test Engine is
    the primary UI automation mechanism.
19. The overlay is display-only. It never displays a value it measured itself;
    measurement stays in Measurement, and averaging and statistical processing
    stay in Aggregation on the recorder. The overlay has no standalone mode and no
    local fallback source (section 12.2).

---

## 22. Open implementation questions

The architecture does not depend on these details. Initial-delivery questions
and deferred OpenGL questions are tracked separately.

### 22.1 Initial delivery

1. Resolved in Phase 1: Vulkan-Utility-Libraries dispatch tables are used,
   pinned with Vulkan-Headers at the same SDK tag. No local `vk.xml`
   generator is needed.
2. Exact Vulkan display-timing extensions, structures, timestamp domains, and

   coexistence behavior for the supported driver set.
3. Packaging layout for mixed 32-bit and 64-bit Steam container visibility.
4. The threshold at which overlay series batches should move from socket records to

   shared memory.
5. The measured rate and batching threshold at which a Work event stream moves

   from synchronous flush to a lazy Asio worker.
6. The fixed packet and bounded-control limits for each channel.

### 22.2 Deferred OpenGL phase

1. The minimum desktop OpenGL and GLES versions for overlay rendering.
2. The safe and supported `dlsym` interposition mechanism across the target

   glibc versions.
3. The startup arbitration event count and timeout.
4. Required preload ordering relative to Steam overlay and common third-party

   interposers.

These are implementation investigations, not reasons to weaken the module,
transport, or dependency boundaries defined above.

---

## 23. Completion criteria

### 23.1 Initial Vulkan delivery

The enhancement is complete when:

- Present and overlay behavior remains correct under Vulkan.
- Adding a native Vulkan hook has the three expected update points and does not
modify existing modules.
- Unsubscribed optional hooks return downstream function pointers.
- Present and display timing share a Frame connection without including or
calling one another.
- Present, display timing, and future tracing modules use the
standard raw-event publication framework.
- No injected framework measurement module directly uses Asio, cereal, or a socket.
- `presentmon` and the injected frameworks use the same standalone Asio connection layer.
- Every socket packet is a bounded cereal Portable Binary archive defined
entirely in C++.
- The handshake accepts only the exact protocol version and build identity, and
deterministically rejects every mismatch.
- Overlay control and series share one Overlay connection; recorder series use
`PostQueued`; control recovers from dropped sends.
- Overlay UI state uses retained components and a single UI store as specified
by the companion accessibility design.
- Every value the overlay shows comes from a recorder display-data record. The
overlay module contains no measurement, averaging, or statistics code and no
standalone fallback, and shows `NA` or stays hidden when recorder data is absent.
- StreamCoordinator and Session public boundaries contain no Vulkan-specific
recorder type.
- Session handles Vulkan through `IInjectionMethod`, and adding a future
injection method does not require changing capture orchestration.
- Captured-process IPC cannot block a present or swap thread.
- Initial unit, integration, and designated Vulkan live-validation targets
pass.

### 23.2 Deferred OpenGL phase

The future OpenGL phase is complete when:

- Session selects Vulkan, OpenGL, or both through `IInjectionMethod`.
- Native GLX and EGL workloads produce present events.
- The OpenGL overlay uses the shared UI, telemetry, and control systems with an
OpenGL renderer.
- Zink does not produce duplicate frame output or duplicate overlay rendering.
- OpenGL-specific unit, integration, and live-validation targets pass.

// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/HookKey.h>
#include <VulkanLayerCore/InstrumentCommands.h>
#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/LayerLookup.h>
#include <VulkanLayerCore/ObserveFacets.h>
#include <VulkanLayerCore/ObserveQueries.h>
#include <VulkanLayerCore/ObserveQuery.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace pmon::lin::vlay {
class AdapterRegistry;
class InstrumentContext;

/// When an observe handler runs relative to the downstream call.
enum class ObserveTiming : uint8_t
{
	/// Before the downstream call, with the arguments the application passed.
	Before,
	/// After the downstream call returned; sees the result (VkResult commands) and the output arguments.
	After,
};

/// Device facts for plain observe handlers. It is a read-only view of the DeviceContext the detour routed to. It
/// exposes no downstream dispatch table for commands; the allowlisted queries (Query and Enumerate, see kObserveQuery)
/// are its only downstream calls. Instrument handlers receive an InstrumentContext instead (see
/// HookSet::InstrumentBefore). The view is built per call and does not outlive it.
class ObserveContext
{
public:
	/// View of `device`, the context the detour routed to; it must outlive the view. `facets` (null for none) is the
	/// facets of the call and must outlive the view too (the registry passes the detour's own facets).
	explicit ObserveContext(const DeviceContext& device, const ObserveFacets* facets = nullptr) noexcept
		: device_(&device)
		, facets_(facets)
	{}
	/// Present batch of a vkQueuePresentKHR call (see ObserveFacets::present); null for other commands.
	[[nodiscard]] const PresentContext* Present() const noexcept
	{
		return facets_ != nullptr ? facets_->present : nullptr;
	}
	/// Swapchain facts of a swapchain create or destroy call (see ObserveFacets::swapchain); null when unknown.
	[[nodiscard]] const SwapchainContext* Swapchain() const noexcept
	{
		return facets_ != nullptr ? facets_->swapchain : nullptr;
	}
	/// Core-assigned device identity (see ContextId).
	[[nodiscard]] ContextId Id() const noexcept { return device_->id; }
	/// Device handle returned to the application.
	[[nodiscard]] VkDevice Device() const noexcept { return device_->device; }
	/// Physical device the device was created on.
	[[nodiscard]] VkPhysicalDevice PhysicalDevice() const noexcept { return device_->physicalDevice; }
	/// Adapter display name from VkPhysicalDeviceProperties (empty when unavailable).
	[[nodiscard]] const std::string& DeviceName() const noexcept { return device_->deviceName; }
	/// Device extensions enabled downstream.
	[[nodiscard]] const std::vector<std::string>& EnabledExtensions() const noexcept
	{
		return device_->enabledExtensions;
	}
	/// Queue family properties of the physical device, indexed by family index.
	[[nodiscard]] const std::vector<VkQueueFamilyProperties>& QueueFamilies() const noexcept
	{
		return device_->queueFamilies;
	}
	/// Identity of `swapchain` (see FindSurfaceId): nothing when the core does not track it. Inside a Before handler of
	/// vkDestroySwapchainKHR the answer is always nothing, because the core removes the swapchain before those handlers
	/// run; they read the swapchain facet instead.
	[[nodiscard]] std::optional<SurfaceId> SurfaceOf(VkSwapchainKHR swapchain) const
	{
		return FindSurfaceId(swapchain);
	}
	/// Calls the query `Member` (see kObserveQuery) with `args` as the command takes them, through the device's
	/// downstream table, or through the instance's for a VkuInstanceDispatchTable member. Returns the command's result;
	/// for a void command, true when the entry point ran. Returns nothing (false for void) when the entry point or the
	/// instance is missing. The query calls downstream directly, so it never re-enters the observers.
	template <auto Member, typename... A>
		requires ObserveQueryable<Member>
	[[nodiscard]] detail::QueryResultFor<Member> Query(A&&... args) const
	{
		using Result = detail::QueryResultFor<Member>;
		const auto fn = QueryEntry_<Member>();
		if (fn == nullptr) {
			return Result{};
		}
		if constexpr (detail::QueryResultOf<detail::CommandSignatureOf<Member>>::kVoid) {
			fn(std::forward<A>(args)...);
			return true;
		} else {
			return Result(fn(std::forward<A>(args)...));
		}
	}
	/// Enumerates the output of `Member` (see kObserveQuery) with the count-then-fill idiom: a call for the count, then
	/// one for the data. `prefix` is the command's arguments before the count pointer. Returns the items, or nothing
	/// when the entry point is missing or a call fails. A VK_INCOMPLETE data call keeps the items it wrote.
	template <auto Member, typename... P>
		requires ObserveQueryable<Member>
	[[nodiscard]] std::optional<std::vector<detail::EnumerateElementOf<Member>>> Enumerate(P... prefix) const
	{
		using Element = detail::EnumerateElementOf<Member>;
		using Sig = detail::CommandSignatureOf<Member>;
		static_assert(sizeof...(P) == detail::EnumerateTraits<Sig>::kPrefix,
					  "Enumerate takes exactly the command's arguments before the count pointer");
		static_assert(detail::QueryResultOf<Sig>::kVoid || std::is_same_v<detail::CommandReturnOf<Member>, VkResult>,
					  "an enumeration command returns void or VkResult");
		const auto fn = QueryEntry_<Member>();
		if (fn == nullptr) {
			return std::nullopt;
		}
		const auto call = [&fn, &prefix...](uint32_t* count, Element* data) {
			if constexpr (detail::QueryResultOf<Sig>::kVoid) {
				fn(prefix..., count, data);
				return true;
			} else {
				const VkResult result = fn(prefix..., count, data);
				return result == VK_SUCCESS || result == VK_INCOMPLETE;
			}
		};
		uint32_t count = 0;
		if (!call(&count, nullptr)) {
			return std::nullopt;
		}
		std::vector<Element> items(count);
		if (items.empty()) {
			return items;
		}
		if (!call(&count, items.data())) {
			return std::nullopt;
		}
		items.resize(std::min<std::size_t>(count, items.size()));
		return items;
	}
protected:
	/// The device the view reads; never null.
	[[nodiscard]] const DeviceContext& Context_() const noexcept { return *device_; }
private:
	/// The downstream entry point `Member` of this device, or of its instance for a VkuInstanceDispatchTable member;
	/// null when the entry point or the instance is missing.
	template <auto Member>
	[[nodiscard]] detail::MemberValueOf<decltype(Member)> QueryEntry_() const noexcept
	{
		if constexpr (std::is_same_v<typename detail::MemberOwner<decltype(Member)>::Type, VkuInstanceDispatchTable>) {
			if (device_->instance == nullptr) {
				return nullptr;
			}
			return device_->instance->dispatch.*Member;
		} else {
			return device_->dispatch.*Member;
		}
	}

	/// The device the view reads; never null.
	const DeviceContext* device_;
	/// Core facts of the call (the detour's facets); null when the call carries none.
	const ObserveFacets* facets_;
};

/// Instrument view of an instrument handler: the device facts of ObserveContext, the command buffer the observed
/// command records into, and Insert for the allowlisted commands (kInstrumentCommand). It exposes no dispatch table and
/// no DeviceContext, so a handler records only through Insert, into the observed buffer.
class InstrumentContext : public ObserveContext
{
public:
	/// View of `device` for a call that records into `commandBuffer` (VK_NULL_HANDLE for a command without one);
	/// `facets` as for ObserveContext. The view must not outlive the call's device and facets.
	InstrumentContext(const DeviceContext& device, const ObserveFacets* facets,
					  const VkCommandBuffer commandBuffer) noexcept
		: ObserveContext(device, facets)
		, commandBuffer_(commandBuffer)
	{}
	/// Command buffer the observed command records into.
	[[nodiscard]] VkCommandBuffer CommandBuffer() const noexcept { return commandBuffer_; }
	/// Records the allowlisted command `Member` (see kInstrumentCommand) into the observed command buffer, with `args`
	/// as the command takes them after the buffer. Does nothing when the entry point is null or no buffer is observed.
	template <auto Member, typename... A>
		requires kInstrumentCommand<Member>
	void Insert(A&&... args) const
	{
		const auto record = Context_().dispatch.*Member;
		if (record == nullptr || commandBuffer_ == VK_NULL_HANDLE) {
			return;
		}
		record(commandBuffer_, std::forward<A>(args)...);
	}
private:
	/// The command buffer the observed command records into (see CommandBuffer).
	VkCommandBuffer commandBuffer_;
};

/// One adapter's handler for one (command, timing) before the registry publishes it. `handler` owns a
/// `std::function` of the handler type the subscription was made with (plain or instrument, see `instruments`).
struct PendingObserve
{
	/// Registration index of the subscribing adapter.
	std::size_t adapter = 0;
	/// True for an instrument handler (takes InstrumentContext); false for a plain handler (takes ObserveContext).
	bool instruments = false;
	/// Type-erased `std::function` of the handler type selected by `instruments`.
	std::shared_ptr<const void> handler;
};

/// Type-independent part of one observed device command: its name and detour getter (what the registry and describe
/// read) plus the publication hooks the registry calls. One instance per observed command exists for the process.
class ObserveCommandBase
{
public:
	/// Derived commands are process singletons; the base is never destroyed through a pointer in production.
	virtual ~ObserveCommandBase() = default;

	/// Vulkan entry point name ("vkCmdDraw"); stable for the process lifetime.
	const char* name = nullptr;
	/// Returns the detour as a void function (the InterceptRow getter).
	PFN_vkVoidFunction (*detour)() = nullptr;

	/// Hook key of `timing` (named "Before:<name>" or "After:<name>").
	[[nodiscard]] HookKey Key(const ObserveTiming timing) const { return keys_[(std::size_t)timing]; }

	/// Publishes `pending` as the live subscriber list for `timing` of `registry` and returns the list's owner, which
	/// the registry keeps alive while the list is published.
	[[nodiscard]] virtual std::shared_ptr<const void> Publish(const AdapterRegistry& registry, ObserveTiming timing,
															  std::span<const PendingObserve> pending) = 0;
	/// Clears the published list for `timing` when it is still `list` (a list another registry published stays).
	virtual void Retract(ObserveTiming timing, const void* list) noexcept = 0;
protected:
	/// Hook keys indexed by ObserveTiming.
	std::array<HookKey, 2> keys_{};
};

/// One observe subscription an adapter made in its Subscribe (type-erased for the registry).
struct ObserveSubscription
{
	/// The observed command.
	ObserveCommandBase* command = nullptr;
	/// Before or After the downstream call.
	ObserveTiming timing = ObserveTiming::Before;
	/// True for an instrument subscription (handler takes InstrumentContext and may insert allowlisted commands).
	bool instruments = false;
	/// Type-erased `std::function` of the handler type selected by `instruments`.
	std::shared_ptr<const void> handler;
};

/// Reports one throwing observe handler of the adapter at `adapter` for `key` through `registry`'s exception log
/// (logged at powers of two per adapter and hook). Defined with AdapterRegistry.
void ReportObserveException(const AdapterRegistry& registry, std::size_t adapter, HookKey key,
							const char* what) noexcept;
/// Logs once per process that an observed command's first handle had no routable device, so the detour returned
/// VK_ERROR_INITIALIZATION_FAILED (or nothing). Defined with AdapterRegistry.
void ReportUnroutableObserve(const char* command) noexcept;

namespace detail {
/// Observed argument type: a pointer to a complete type becomes pointer-to-const; handles (pointers to incomplete
/// structs such as VkCommandBuffer, VkBuffer on 64-bit, or void*) keep their type. Vulkan defines no `*_T` structs,
/// so the answer is the same in every translation unit.
template <typename T>
concept CompletePointee = requires { sizeof(T); };
template <typename T>
struct ObservedArg
{
	/// The argument type handlers receive.
	using Type = T;
};
template <typename T>
	requires CompletePointee<T>
struct ObservedArg<T*>
{
	/// Pointer to const of the pointee.
	using Type = const T*;
};

/// First parameter type of the handlers of one kind: instrument handlers get the instrument view, plain handlers the
/// observe view.
template <bool Instruments>
struct ObserveContextOf
{
	/// The context parameter type.
	using Type = const ObserveContext&;
};
template <>
struct ObserveContextOf<true>
{
	/// The context parameter type.
	using Type = const InstrumentContext&;
};

/// Handler function type for `Timing` and kind `Instruments` of a command returning `R` with arguments `A...`:
/// void(context, observed arguments...). After handlers of VkResult commands also take the result after the context.
template <ObserveTiming Timing, bool Instruments, typename R, typename... A>
struct ObserveHandlerOf
{
	/// The handler function type.
	using Type = void(typename ObserveContextOf<Instruments>::Type, typename ObservedArg<A>::Type...);
};
template <bool Instruments, typename R, typename... A>
	requires(!std::is_void_v<R>)
struct ObserveHandlerOf<ObserveTiming::After, Instruments, R, A...>
{
	/// The handler function type.
	using Type = void(typename ObserveContextOf<Instruments>::Type, R, typename ObservedArg<A>::Type...);
};

/// True when `Member` is the dispatch-table member `Target`: same member pointer type and value. Any other member type
/// is false, so the comparison never sees two different member pointer types.
template <auto Member, auto Target>
consteval bool IsMember()
{
	if constexpr (std::is_same_v<decltype(Member), decltype(Target)>) {
		return Member == Target;
	} else {
		return false;
	}
}

/// Instrument deny list: (command, timing) pairs where the command buffer is not in the recording state, so recording
/// into it would be invalid. Before vkBeginCommandBuffer the buffer is not recording; after vkEndCommandBuffer it no
/// longer is; vkResetCommandBuffer leaves it not recording. This is the one reviewed place for the list.
template <auto Member, ObserveTiming Timing>
consteval bool InstrumentDenied()
{
	return (Timing == ObserveTiming::Before && IsMember<Member, &VkuDeviceDispatchTable::BeginCommandBuffer>()) ||
		   (Timing == ObserveTiming::After && IsMember<Member, &VkuDeviceDispatchTable::EndCommandBuffer>()) ||
		   IsMember<Member, &VkuDeviceDispatchTable::ResetCommandBuffer>();
}

/// Signature facts of an observe target. The primary template matches every member that is not a command of the
/// dispatch table, so the facts are absent and ObserveAccepts is false for it.
template <typename MemberType, ObserveTiming Timing, bool Instruments>
struct ObserveSignature
{
	/// False: the member is not a command of the dispatch table.
	static constexpr bool kCommand = false;
};
template <typename R, typename First, typename... Rest, ObserveTiming Timing, bool Instruments>
struct ObserveSignature<R (*VkuDeviceDispatchTable::*)(First, Rest...), Timing, Instruments>
{
	/// True: the member is a dispatch-table command.
	static constexpr bool kCommand = true;
	/// True when the command returns void or VkResult.
	static constexpr bool kReturnOk = std::is_void_v<R> || std::is_same_v<R, VkResult>;
	/// True when the first argument is a VkDevice, VkQueue or VkCommandBuffer (the handle that routes the call).
	static constexpr bool kFirstOk =
		std::is_same_v<First, VkDevice> || std::is_same_v<First, VkQueue> || std::is_same_v<First, VkCommandBuffer>;
	/// True when the first argument is a VkCommandBuffer, the only handle an instrument handler may act on.
	static constexpr bool kFirstIsCommandBuffer = std::is_same_v<First, VkCommandBuffer>;
	/// The handler type of this target at `Timing` and kind `Instruments`.
	using Handler = typename ObserveHandlerOf<Timing, Instruments, R, First, Rest...>::Type;
};
} // namespace detail

/// True when `Fn` may subscribe to the dispatch-table command `Member` at `Timing`, as an instrument handler when
/// `Instruments`: the command returns void or VkResult and takes a device, queue or command-buffer first; an instrument
/// handler additionally needs a command-buffer first argument and a command outside the InstrumentDenied list; and
/// `Fn` converts to the handler type. HookSet's subscription methods are constrained by it, so an unsupported
/// subscription is rejected at the call (and tests can check it with requires-expressions).
template <auto Member, ObserveTiming Timing, bool Instruments, typename Fn>
concept ObserveAccepts =
	detail::ObserveSignature<decltype(Member), Timing, Instruments>::kCommand &&
	detail::ObserveSignature<decltype(Member), Timing, Instruments>::kReturnOk &&
	detail::ObserveSignature<decltype(Member), Timing, Instruments>::kFirstOk &&
	(!Instruments || (detail::ObserveSignature<decltype(Member), Timing, Instruments>::kFirstIsCommandBuffer &&
					  !detail::InstrumentDenied<Member, Timing>())) &&
	std::is_constructible_v<
		std::function<typename detail::ObserveSignature<decltype(Member), Timing, Instruments>::Handler>, Fn>;

namespace detail {
/// One subscriber of a published list: a plain handler or an instrument handler, selected by `instruments`.
template <typename Plain, typename Instrument>
struct ObserveEntry
{
	/// Registration index of the subscribing adapter.
	std::size_t adapter = 0;
	/// True when `instrument` is the handler; otherwise `plain` is.
	bool instruments = false;
	/// Plain handler; empty for an instrument entry.
	std::function<Plain> plain;
	/// Instrument handler; empty for a plain entry.
	std::function<Instrument> instrument;
};

/// Published subscriber list of one (command, timing). Immutable once published; owned by the registry that
/// published it and retracted before that registry is destroyed.
template <typename Plain, typename Instrument>
struct ObserveList
{
	/// Registry that published the list (for exception reporting).
	const AdapterRegistry* registry = nullptr;
	/// Hook key the list serves.
	HookKey key = nullptr;
	/// Subscribers in registration order, plain and instrument mixed.
	std::vector<ObserveEntry<Plain, Instrument>> entries;
};

/// Command buffer a call records into: its first handle when that is a VkCommandBuffer, null for every other command.
template <typename First>
VkCommandBuffer RecordedBuffer([[maybe_unused]] const First& first) noexcept
{
	if constexpr (std::is_same_v<First, VkCommandBuffer>) {
		return first;
	} else {
		return VK_NULL_HANDLE;
	}
}

/// Calls every subscriber of `list` (reverse registration order when `Reverse`) with the device and `args`, isolating
/// exceptions: a throwing handler is reported and the next one still runs. Null `list` (nothing published) does
/// nothing. Plain handlers get an ObserveContext over `device` and `facets` (null for none); instrument handlers get an
/// InstrumentContext over the same and `commandBuffer` (the buffer the call records into, see RecordedBuffer). The
/// direction is a template argument: every caller knows it at compile time, and a runtime flag would be one more
/// argument on the hot path.
template <bool Reverse, typename Plain, typename Instrument, typename... Args>
void RunSubscribers(const ObserveList<Plain, Instrument>* list, const DeviceContext& device,
					const ObserveFacets* facets, const VkCommandBuffer commandBuffer, Args&... args) noexcept
{
	if (list == nullptr) {
		return;
	}
	// Index loop over the published array: this runs on every observed call, so it avoids reverse iterators and a
	// per-entry lambda (both cost a call each in unoptimized builds).
	const ObserveEntry<Plain, Instrument>* entries = list->entries.data();
	const std::size_t count = list->entries.size();
	for (std::size_t i = 0; i < count; ++i) {
		const ObserveEntry<Plain, Instrument>& entry = entries[Reverse ? count - 1 - i : i];
		try {
			if (entry.instruments) {
				entry.instrument(InstrumentContext(device, facets, commandBuffer), args...);
			} else {
				entry.plain(ObserveContext(device, facets), args...);
			}
		} catch (const std::exception& e) {
			ReportObserveException(*list->registry, entry.adapter, list->key, e.what());
		} catch (...) {
			ReportObserveException(*list->registry, entry.adapter, list->key, nullptr);
		}
	}
}
} // namespace detail

/// Entry point name of the VkuDeviceDispatchTable member `Member` (`&VkuDeviceDispatchTable::CmdDraw` is "vkCmdDraw").
template <auto Member>
std::string ObserveCommandName()
{
	return "vk" + detail::MemberNameAfter(__PRETTY_FUNCTION__, "Member = ");
}

namespace detail {
/// True when the dispatch-table member `Member` is a vkDestroy* or vkFree* command. Compile time (same member-name
/// reading as ObserveCommandName), so a command's Before loop direction is a constant at every call site.
template <auto Member>
consteval bool IsTeardownCommand()
{
	constexpr std::string_view pretty = __PRETTY_FUNCTION__;
	constexpr std::string_view marker = "Member = ";
	constexpr std::size_t markerAt = pretty.find(marker);
	static_assert(markerAt != std::string_view::npos, "member name marker missing from the pretty function name");
	constexpr std::string_view tail = pretty.substr(markerAt + marker.size());
	constexpr std::size_t scope = tail.rfind("::");
	static_assert(scope != std::string_view::npos, "member name is qualified by its table");
	constexpr std::string_view name = tail.substr(scope + 2);
	return name.starts_with("Destroy") || name.starts_with("Free");
}
} // namespace detail

/// Name of an observe hook: timing and entry point ("Before:vkCmdDraw").
template <auto Member, ObserveTiming Timing>
std::string ObserveHookName()
{
	return std::string(Timing == ObserveTiming::Before ? "Before:" : "After:") + ObserveCommandName<Member>();
}

/// Descriptor storage for one observe hook; its address is the hook's key.
template <auto Member, ObserveTiming Timing>
inline constexpr HookDescriptor kObserveDescriptor{.name = &ObserveHookName<Member, Timing>};

/// Returns the key of the observe hook of `Member` (a VkuDeviceDispatchTable member) at `Timing`.
template <auto Member, ObserveTiming Timing>
	requires std::is_member_object_pointer_v<decltype(Member)>
[[nodiscard]] constexpr HookKey ObserveKeyOf()
{
	return &kObserveDescriptor<Member, Timing>;
}

/// One observed device command. `Member` is a VkuDeviceDispatchTable member; `Sig` is its signature `R(First, Rest...)`
/// (the primary template takes it from `Member`). The detour is the function the layer hands out in place of the
/// downstream command. It forwards exactly once with the original arguments and returns the downstream result; the
/// subscriber lists it reads are published by the registry (see ObserveCommandBase).
template <auto Member, typename Sig = typename detail::MemberSignature<decltype(Member)>::Type>
class ObserveCommand;

template <auto Member, typename R, typename First, typename... Rest>
class ObserveCommand<Member, R(First, Rest...)> final : public ObserveCommandBase
{
	static_assert(std::is_void_v<R> || std::is_same_v<R, VkResult>,
				  "observe supports commands that return void or VkResult");
	static_assert(std::is_same_v<First, VkDevice> || std::is_same_v<First, VkQueue> ||
					  std::is_same_v<First, VkCommandBuffer>,
				  "observe supports commands whose first argument is a VkDevice, VkQueue or VkCommandBuffer");
public:
	/// Handler function type for `Timing` and kind `Instruments` (void(context, [VkResult,] observed arguments...));
	/// plain handlers take an ObserveContext, instrument handlers an InstrumentContext.
	template <ObserveTiming Timing, bool Instruments = false>
	using Handler = typename detail::ObserveHandlerOf<Timing, Instruments, R, First, Rest...>::Type;
	/// True for vkDestroy* and vkFree*: Before handlers run in reverse registration order (teardown unwinds the build).
	static constexpr bool kReverseBefore = detail::IsTeardownCommand<Member>();

	/// The command's process-lifetime singleton (its detour and subscriber lists live here).
	static ObserveCommand& Instance()
	{
		static ObserveCommand instance;
		return instance;
	}

	/// Detour the layer hands out for the command. Routes by the first handle (lock-free for the route table), runs
	/// the Before handlers, forwards once, runs the After handlers with the result, and returns the result.
	static VKAPI_ATTR R VKAPI_CALL Detour(First first, Rest... rest)
	{
		ObserveCommand& self = Instance();
		std::shared_ptr<const DeviceContext> keepAlive;
		const DeviceContext* device =
			first != nullptr ? FindDeviceContextByKey(DispatchKey(first), keepAlive) : nullptr;
		if (device == nullptr || device->dispatch.*Member == nullptr) {
			if (!self.unroutableLogged_.exchange(true)) {
				ReportUnroutableObserve(self.name_.c_str());
			}
			if constexpr (std::is_void_v<R>) {
				return;
			} else {
				return VK_ERROR_INITIALIZATION_FAILED;
			}
		}
		RunBeforeOn_(self, *device, nullptr, detail::RecordedBuffer(first), first, rest...);
		if constexpr (std::is_void_v<R>) {
			(device->dispatch.*Member)(first, rest...);
			RunAfterOn_(self, *device, nullptr, detail::RecordedBuffer(first), first, rest...);
		} else {
			const R result = (device->dispatch.*Member)(first, rest...);
			RunAfterOn_(self, *device, nullptr, detail::RecordedBuffer(first), result, first, rest...);
			return result;
		}
	}

	/// Runs the Before handlers of the command for a call the core routed itself. Core-observable commands (see
	/// InterceptRow::coreObservable) keep their core detour; the core calls this from it, passing the device it routed
	/// to and the facets it knows (null when none). Plain handlers see `facets`; the handlers run in registration
	/// order, or reverse for vkDestroy* and vkFree* (teardown unwinds the way it was built). Exceptions are isolated.
	static void RunBefore(const DeviceContext& device, const ObserveFacets* facets, First first, Rest... rest) noexcept
	{
		RunBeforeOn_(Instance(), device, facets, detail::RecordedBuffer(first), first, rest...);
	}

	/// Runs the After handlers of a VkResult command for a call the core routed itself (see RunBefore). After handlers
	/// run in reverse registration order, nesting inside the Before handlers.
	static void RunAfter(const DeviceContext& device, const ObserveFacets* facets, const VkResult result, First first,
						 Rest... rest) noexcept
		requires std::is_same_v<R, VkResult>
	{
		RunAfterOn_(Instance(), device, facets, detail::RecordedBuffer(first), result, first, rest...);
	}

	/// Void-command form of RunAfter (see the VkResult form): the same After handlers without a result.
	static void RunAfter(const DeviceContext& device, const ObserveFacets* facets, First first, Rest... rest) noexcept
		requires std::is_void_v<R>
	{
		RunAfterOn_(Instance(), device, facets, detail::RecordedBuffer(first), first, rest...);
	}

	/// See ObserveCommandBase::Publish.
	std::shared_ptr<const void> Publish(const AdapterRegistry& registry, const ObserveTiming timing,
										const std::span<const PendingObserve> pending) override
	{
		if (timing == ObserveTiming::Before) {
			return PublishTo_<ObserveTiming::Before>(before_, registry, Key(timing), pending);
		}
		return PublishTo_<ObserveTiming::After>(after_, registry, Key(timing), pending);
	}

	/// See ObserveCommandBase::Retract.
	void Retract(const ObserveTiming timing, const void* list) noexcept override
	{
		if (timing == ObserveTiming::Before) {
			RetractFrom_<ObserveTiming::Before>(before_, list);
		} else {
			RetractFrom_<ObserveTiming::After>(after_, list);
		}
	}
private:
	/// Published subscriber list type of one timing (plain and instrument handlers of that timing).
	template <ObserveTiming Timing>
	using ListOf = detail::ObserveList<Handler<Timing, false>, Handler<Timing, true>>;

	/// One subscriber entry of a published list of one timing.
	template <ObserveTiming Timing>
	using EntryOf = detail::ObserveEntry<Handler<Timing, false>, Handler<Timing, true>>;

	/// Sets the name, detour getter and keys; only Instance() constructs the command.
	ObserveCommand()
	{
		name_ = ObserveCommandName<Member>();
		name = name_.c_str();
		detour = &DetourAsVoid_;
		keys_ = {ObserveKeyOf<Member, ObserveTiming::Before>(), ObserveKeyOf<Member, ObserveTiming::After>()};
	}

	/// Runs the Before list of `self` for one call (`self` is the caller's Instance(), so the hot path reads the
	/// singleton once). The loop direction is the command's compile-time constant kReverseBefore.
	template <typename... Args>
	static void RunBeforeOn_(const ObserveCommand& self, const DeviceContext& device, const ObserveFacets* facets,
							 const VkCommandBuffer commandBuffer, Args&... args) noexcept
	{
		// Checked here so a command with no published observers makes no call (the hot path of every unobserved
		// command, one load and a branch).
		if (const auto* list = self.before_.load(); list != nullptr) {
			detail::RunSubscribers<kReverseBefore>(list, device, facets, commandBuffer, args...);
		}
	}

	/// Runs the After list of `self` for one call; After handlers always run in reverse registration order.
	template <typename... Args>
	static void RunAfterOn_(const ObserveCommand& self, const DeviceContext& device, const ObserveFacets* facets,
							const VkCommandBuffer commandBuffer, Args&... args) noexcept
	{
		if (const auto* list = self.after_.load(); list != nullptr) {
			detail::RunSubscribers<true>(list, device, facets, commandBuffer, args...);
		}
	}

	/// Detour as the void function the intercept table stores.
	static PFN_vkVoidFunction DetourAsVoid_() { return reinterpret_cast<PFN_vkVoidFunction>(&Detour); }

	/// Builds and publishes the list for one timing into `slot`; the returned owner keeps it alive. Each pending
	/// subscriber's type-erased handler is the std::function of its kind (plain or instrument).
	template <ObserveTiming Timing>
	static std::shared_ptr<const void> PublishTo_(std::atomic<const ListOf<Timing>*>& slot,
												  const AdapterRegistry& registry, const HookKey key,
												  const std::span<const PendingObserve> pending)
	{
		auto list = std::make_shared<ListOf<Timing>>();
		list->registry = &registry;
		list->key = key;
		list->entries.reserve(pending.size());
		for (const PendingObserve& subscriber : pending) {
			EntryOf<Timing> entry;
			entry.adapter = subscriber.adapter;
			entry.instruments = subscriber.instruments;
			if (subscriber.instruments) {
				entry.instrument = *static_cast<const std::function<Handler<Timing, true>>*>(subscriber.handler.get());
			} else {
				entry.plain = *static_cast<const std::function<Handler<Timing, false>>*>(subscriber.handler.get());
			}
			list->entries.push_back(std::move(entry));
		}
		slot.store(list.get());
		return list;
	}

	/// Clears `slot` when it still holds `list`.
	template <ObserveTiming Timing>
	static void RetractFrom_(std::atomic<const ListOf<Timing>*>& slot, const void* list) noexcept
	{
		const auto* expected = static_cast<const ListOf<Timing>*>(list);
		slot.compare_exchange_strong(expected, nullptr);
	}

	/// Before subscribers of the command; null when none is published.
	std::atomic<const ListOf<ObserveTiming::Before>*> before_{nullptr};
	/// After subscribers of the command; null when none is published.
	std::atomic<const ListOf<ObserveTiming::After>*> after_{nullptr};
	/// True once the unroutable-first-handle message was logged.
	std::atomic<bool> unroutableLogged_{false};
	/// Storage for `name` (the entry point name).
	std::string name_;
};
} // namespace pmon::lin::vlay

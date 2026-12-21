// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

namespace pmon::lin::vlay {
/// Static descriptor behind a HookKey: one instance exists per subscribable hook.
struct HookDescriptor
{
	/// Returns the hook's name (e.g. "MutatePresentAugment" or "After:vkCmdDraw") for describe output and logs.
	std::string (*name)() = nullptr;
};

/// Identity of one hook. Keys are the addresses of per-hook descriptors, so they are keyed by the member function
/// pointer itself; there is no parallel hook enumeration to keep in sync.
using HookKey = const HookDescriptor*;

namespace detail {
/// Member name the compiler spells after `marker` in `pretty` (the __PRETTY_FUNCTION__ of a function template whose
/// argument is a member pointer). Clang prints "[Hook = &ns::C::Name]" and GCC "[with auto Hook = &ns::C::Name; ...]".
/// Returns `pretty` whole when the marker is absent.
inline std::string MemberNameAfter(const std::string& pretty, const std::string_view marker)
{
	const std::size_t start = pretty.find(marker);
	if (start == std::string::npos) {
		return pretty;
	}
	const std::size_t first = start + marker.size();
	const std::size_t end = pretty.find_first_of(";,]", first);
	const std::string qualified = pretty.substr(first, end - first);
	const std::size_t separator = qualified.rfind("::");
	return separator == std::string::npos ? qualified : qualified.substr(separator + 2);
}

/// Extracts the member function name from the compiler's spelling of this specialization.
template <auto Hook>
std::string DeriveHookName()
{
	return MemberNameAfter(__PRETTY_FUNCTION__, "Hook = ");
}

/// Descriptor storage for one hook; its address is the hook's key.
template <auto Hook>
inline constexpr HookDescriptor kHookDescriptor{.name = &DeriveHookName<Hook>};

/// Class that declares the member function type `T`.
template <typename T>
struct HookOwner;
template <typename R, typename C, typename... A>
struct HookOwner<R (C::*)(A...)>
{
	/// The declaring class.
	using Type = C;
};
template <typename R, typename C, typename... A>
struct HookOwner<R (C::*)(A...) const>
{
	/// The declaring class.
	using Type = C;
};
} // namespace detail

/// Returns the key of the adapter hook `Hook` (a pointer to an adapter member function).
template <auto Hook>
	requires std::is_member_function_pointer_v<decltype(Hook)>
[[nodiscard]] constexpr HookKey HookKeyOf()
{
	return &detail::kHookDescriptor<Hook>;
}
} // namespace pmon::lin::vlay

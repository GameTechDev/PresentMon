// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vulkan_core.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <type_traits>

namespace pmon::lin::vlay {
/// True when ObserveContext::Query and Enumerate may call the dispatch-table command `Member`. The default is false,
/// so a command is queryable only when a domain header (Queries/*.h, aggregated by ObserveQueries.h) specializes it.
/// Rule for those specializations: Get and Enumerate commands only. A query changes no state, creates no object,
/// waits on nothing and blocks on nothing. Adding a query is one reviewed line in its domain header.
template <auto Member>
inline constexpr bool kObserveQuery = false;

/// A dispatch-table command an observer may query (see kObserveQuery).
template <auto Member>
concept ObserveQueryable = kObserveQuery<Member>;

namespace detail {
/// Class type that declares the data member pointer `T`.
template <typename T>
struct MemberOwner;
template <typename T, typename C>
struct MemberOwner<T C::*>
{
	/// The declaring class.
	using Type = C;
};

/// Value type of a data member pointer: the function pointer PFN_vkX of a dispatch-table member.
template <typename T>
struct MemberValue;
template <typename T, typename C>
struct MemberValue<T C::*>
{
	/// The member's value type.
	using Type = T;
};
/// Value type of the data member pointer `T` (see MemberValue).
template <typename T>
using MemberValueOf = typename MemberValue<T>::Type;

/// Signature `R(A...)` of a member function pointer of the dispatch table (`PFN` members: `R (*C::*)(A...)`).
template <typename T>
struct MemberSignature;
template <typename C, typename R, typename... A>
struct MemberSignature<R (*C::*)(A...)>
{
	/// The command's function type.
	using Type = R(A...);
};
/// Signature `R(A...)` of the dispatch-table command `Member`.
template <auto Member>
using CommandSignatureOf = typename MemberSignature<decltype(Member)>::Type;

/// Result of Query for a command of signature `Sig`: the optional result for a command that returns a value, and bool
/// for a void command (true when the entry point ran).
template <typename Sig>
struct QueryResultOf;
template <typename R, typename... A>
struct QueryResultOf<R(A...)>
{
	/// False: the command returns a value.
	static constexpr bool kVoid = false;
	/// The optional result type.
	using Type = std::optional<R>;
};
template <typename... A>
struct QueryResultOf<void(A...)>
{
	/// True: the command returns nothing.
	static constexpr bool kVoid = true;
	/// Bool for void commands.
	using Type = bool;
};
/// Result type of Query for the dispatch-table command `Member`.
template <auto Member>
using QueryResultFor = typename QueryResultOf<CommandSignatureOf<Member>>::Type;

/// Count-then-fill shape of an enumeration command of signature `Sig`: the last two arguments are the count pointer
/// (uint32_t*) and the data pointer (T*), and the arguments before them are the prefix. A signature of another shape
/// has no members, so an Enumerate on it is a substitution failure (a constraint), not a hard error.
template <typename Sig>
struct EnumerateTraits
{
};
template <typename R, typename... A>
	requires(sizeof...(A) >= 2 && std::is_same_v<std::tuple_element_t<sizeof...(A) - 2, std::tuple<A...>>, uint32_t*>)
struct EnumerateTraits<R(A...)>
{
	/// Number of prefix arguments (the arguments before the count pointer).
	static constexpr std::size_t kPrefix = sizeof...(A) - 2;
	/// The element type: the pointee of the data pointer.
	using Element = std::remove_pointer_t<std::tuple_element_t<kPrefix + 1, std::tuple<A...>>>;
};
/// Element type of the enumeration command `Member` (see EnumerateTraits).
template <auto Member>
using EnumerateElementOf = typename EnumerateTraits<CommandSignatureOf<Member>>::Element;

/// Return type of a command signature `Sig` (see CommandReturnOf).
template <typename Sig>
struct SignatureReturn;
template <typename R, typename... A>
struct SignatureReturn<R(A...)>
{
	/// The command's return type.
	using Type = R;
};
/// Return type of the dispatch-table command `Member`.
template <auto Member>
using CommandReturnOf = typename SignatureReturn<CommandSignatureOf<Member>>::Type;
} // namespace detail
} // namespace pmon::lin::vlay

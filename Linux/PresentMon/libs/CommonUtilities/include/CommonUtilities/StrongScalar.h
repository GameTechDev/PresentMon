// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <type_traits>

namespace pmon::lin::util {
template <typename Derived, std::integral Value>
struct StrongScalarBase
{
	Value value{};

	constexpr StrongScalarBase() = default;
	constexpr explicit StrongScalarBase(const Value v) noexcept
		: value(v)
	{}

	[[nodiscard]] friend bool operator==(const Derived& a, const Derived& b) noexcept { return a.value == b.value; }
	[[nodiscard]] friend auto operator<=>(const Derived& a, const Derived& b) noexcept { return a.value <=> b.value; }
};

/// Strong scalar that may be unset; `value` equals `NullValue` when unset.
template <typename Derived, std::integral Value, Value NullValue>
struct NullableStrongScalarBase
{
	static constexpr Value kNull = NullValue;

	Value value{NullValue};

	constexpr NullableStrongScalarBase() = default;
	constexpr explicit NullableStrongScalarBase(const Value v) noexcept
		: value(v)
	{}

	[[nodiscard]] explicit constexpr operator bool() const noexcept { return value != kNull; }

	[[nodiscard]] friend bool operator==(const Derived& a, const Derived& b) noexcept { return a.value == b.value; }
	[[nodiscard]] friend auto operator<=>(const Derived& a, const Derived& b) noexcept { return a.value <=> b.value; }
};

template <typename StrongScalar>
struct StrongScalarHash
{
	[[nodiscard]] std::size_t operator()(const StrongScalar& id) const noexcept
	{
		return std::hash<std::remove_cvref_t<decltype(id.value)>>{}(id.value);
	}
};
} // namespace pmon::lin::util

#define PMON_STRONG_SCALAR(Name, ValueType)                                                                            \
	struct Name : ::pmon::lin::util::StrongScalarBase<Name, ValueType>                                                 \
	{                                                                                                                  \
		using Base = ::pmon::lin::util::StrongScalarBase<Name, ValueType>;                                             \
		using Base::Base;                                                                                              \
	};

#define PMON_NULLABLE_STRONG_SCALAR(Name, ValueType, NullValue)                                                        \
	struct Name : ::pmon::lin::util::NullableStrongScalarBase<Name, ValueType, static_cast<ValueType>(NullValue)>      \
	{                                                                                                                  \
		using Base = ::pmon::lin::util::NullableStrongScalarBase<Name, ValueType, static_cast<ValueType>(NullValue)>;  \
		using Base::Base;                                                                                              \
	};

#define PMON_STRONG_SCALAR_HASHER(StrongScalarType)                                                                    \
	template <>                                                                                                        \
	struct hash<StrongScalarType> : ::pmon::lin::util::StrongScalarHash<StrongScalarType>                              \
	{                                                                                                                  \
	};

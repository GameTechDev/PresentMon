// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <iosfwd>

namespace pmon::lin::msr {
/// How a stream value is encoded in \ref StreamPayload and rendered for export.
enum class ValueKind : std::uint8_t
{
	Float,
	Integer,
	Hex,
	Scientific,
	String,
};

/// Physical dimension for storage, export, and display scaling (closed enum; extend here when needed).
enum class PhysicalUnit : std::uint16_t
{
	None,
	/// Time; sub-multiples use \ref ScalePrefix (e.g. Milli for millisecond magnitudes).
	Second,
	Hertz,
	Frame,
	Byte,
	Bit,
	Pixel,
	Texel,
	Vertex,
	Triangle,
	DrawCall,
	ShaderInvocation,
	Watt,
	Joule,
	Volt,
	Ampere,
	DegreeCelsius,
	Kelvin,
	Fahrenheit,
	Pascal,
	Bar,
	Meter,
	MeterPerSecond,
	Radian,
	Degree,
	Percent,
	Ratio,
	Count,
	OpaqueIdentifier,
	Dimensionless,
};

/// SI decimal exponents use \f$10^{n}\f$; IEC binary steps use \f$2^{10 \times step}\f$ (\c step ≥ 1).
enum class ScalePrefix : std::int8_t
{
	Femto = -15,
	Pico = -12,
	Nano = -9,
	Micro = -6,
	Milli = -3,
	Centi = -2,
	Deci = -1,
	None = 0,
	Deca = 1,
	Hecto = 2,
	Kilo = 3,
	Mega = 6,
	Giga = 9,
	Tera = 12,
	Peta = 15,
	Kibi = 100,
	Mebi = 101,
	Gibi = 102,
	Tebi = 103,
	Pebi = 104,
};

/// Prefix applied to the numeric magnitude of a \ref PhysicalUnit.
struct UnitScale
{
	ScalePrefix prefix = ScalePrefix::None;
};

/// Provider-declared value semantics propagated through catalog and export (no catalog-id switches in Reporting).
struct StreamValueFormat
{
	ValueKind kind = ValueKind::Float;
	/// Fractional digits for \ref ValueKind::Float; total mantissa digits for \ref ValueKind::Scientific.
	std::uint8_t places = 3;
	PhysicalUnit unit = PhysicalUnit::None;
	/// Prefix of numeric magnitudes on the wire and in CSV export (must match).
	UnitScale exportScale{};
	/// Recommended prefix for human-facing display (UI / reports); export uses \ref exportScale.
	UnitScale displayScale{};
	/// Frame CSV: subtract segment recording start from stored time magnitudes before export.
	bool sessionRelativeTime = false;
};

[[nodiscard]] double ScalePrefixFactor(ScalePrefix prefix);

[[nodiscard]] double ApplyUnitScale(double magnitude, PhysicalUnit unit, UnitScale fromScale, UnitScale toScale);

/// Converts a byte count into magnitudes matching \p format (\ref PhysicalUnit::Byte, \ref exportScale).
[[nodiscard]] double EncodeByteCountForFormat(double bytes, const StreamValueFormat& format);

/// Appends one CSV field for \p payload using export scale and kind from \p format.
void AppendExportCsvField(std::ostream& out, const StreamPayload& payload, const StreamValueFormat& format);

/// Appends a numeric field already in \ref StreamValueFormat::exportScale (frame-derived columns).
void AppendExportMagnitude(std::ostream& out, double magnitude, const StreamValueFormat& format);
} // namespace pmon::lin::msr

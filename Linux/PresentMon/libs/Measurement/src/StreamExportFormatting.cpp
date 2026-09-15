// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamValueFormat.h>

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <ostream>
#include <string>
#include <variant>

namespace pmon::lin::msr {
namespace {
[[nodiscard]] bool IsBinaryPrefix_(const ScalePrefix prefix) { return static_cast<int>(prefix) >= 100; }

[[nodiscard]] int BinaryExponent_(const ScalePrefix prefix) { return static_cast<int>(prefix) - 99; }

[[nodiscard]] double DecimalPrefixFactor_(const ScalePrefix prefix)
{
	if (prefix == ScalePrefix::None) {
		return 1.0;
	}
	return std::pow(10.0, static_cast<double>(static_cast<int>(prefix)));
}

[[nodiscard]] double PrefixFactor_(const ScalePrefix prefix)
{
	if (prefix == ScalePrefix::None) {
		return 1.0;
	}
	if (IsBinaryPrefix_(prefix)) {
		return std::pow(1024.0, static_cast<double>(BinaryExponent_(prefix)));
	}
	return DecimalPrefixFactor_(prefix);
}

void AppendCsvStringField_(std::ostream& out, const std::string& value)
{
	if (value.find_first_of(",\"\n") == std::string::npos) {
		out << value;
		return;
	}
	out << '"';
	for (const char ch : value) {
		if (ch == '"') {
			out << "\"\"";
		} else {
			out << ch;
		}
	}
	out << '"';
}

[[nodiscard]] std::optional<double> PayloadAsMagnitude_(const StreamPayload& payload)
{
	return StreamPayloadAsDouble(payload);
}

void AppendHex_(std::ostream& out, const StreamPayload& payload)
{
	const std::ios_base::fmtflags previousFlags = out.flags();
	const std::streamsize previousPrecision = out.precision();
	const std::streamsize previousWidth = out.width();
	const std::ostream::char_type previousFill = out.fill();
	out << std::uppercase << std::hex;
	if (const auto* asU64 = std::get_if<std::uint64_t>(&payload)) {
		out << "0x" << *asU64;
	} else if (const auto* asU32 = std::get_if<std::uint32_t>(&payload)) {
		out << "0x" << *asU32;
	} else if (const auto* asI32 = std::get_if<std::int32_t>(&payload)) {
		out << "0x" << static_cast<std::uint32_t>(*asI32);
	} else if (const auto* asDouble = std::get_if<double>(&payload)) {
		out << "0x" << static_cast<std::uint64_t>(*asDouble);
	}
	out.flags(previousFlags);
	out.precision(previousPrecision);
	out.width(previousWidth);
	out.fill(previousFill);
}

void AppendInteger_(std::ostream& out, const StreamPayload& payload)
{
	if (const auto* asU64 = std::get_if<std::uint64_t>(&payload)) {
		out << *asU64;
		return;
	}
	if (const auto* asU32 = std::get_if<std::uint32_t>(&payload)) {
		out << *asU32;
		return;
	}
	if (const auto* asI32 = std::get_if<std::int32_t>(&payload)) {
		out << *asI32;
		return;
	}
	if (const auto magnitude = PayloadAsMagnitude_(payload)) {
		out << static_cast<std::int64_t>(*magnitude);
	}
}

void AppendFloat_(std::ostream& out, const double magnitude, const std::uint8_t places)
{
	out << std::fixed << std::setprecision(static_cast<int>(places)) << magnitude;
}

void AppendScientific_(std::ostream& out, const double magnitude, const std::uint8_t mantissaDigits)
{
	const int precision = mantissaDigits > 0 ? static_cast<int>(mantissaDigits) - 1 : 0;
	out << std::scientific << std::setprecision(precision) << magnitude;
}
} // namespace

double ScalePrefixFactor(const ScalePrefix prefix) { return PrefixFactor_(prefix); }

double ApplyUnitScale(const double magnitude, const PhysicalUnit unit, const UnitScale fromScale,
					  const UnitScale toScale)
{
	(void)unit;
	const double fromFactor = PrefixFactor_(fromScale.prefix);
	const double toFactor = PrefixFactor_(toScale.prefix);
	if (fromFactor == 0.0 || toFactor == 0.0) {
		return magnitude;
	}
	return magnitude * fromFactor / toFactor;
}

double EncodeByteCountForFormat(const double bytes, const StreamValueFormat& format)
{
	return ApplyUnitScale(bytes, PhysicalUnit::Byte, UnitScale{}, format.exportScale);
}

void AppendExportMagnitude(std::ostream& out, const double magnitude, const StreamValueFormat& format)
{
	if (format.kind == ValueKind::Integer) {
		out << static_cast<std::int64_t>(magnitude);
		return;
	}
	if (format.kind == ValueKind::Scientific) {
		AppendScientific_(out, magnitude, format.places);
		return;
	}
	AppendFloat_(out, magnitude, format.places);
}

void AppendExportCsvField(std::ostream& out, const StreamPayload& payload, const StreamValueFormat& format)
{
	if (format.kind == ValueKind::String) {
		if (const auto* asString = std::get_if<std::string>(&payload)) {
			AppendCsvStringField_(out, *asString);
		}
		return;
	}
	if (format.kind == ValueKind::Hex) {
		AppendHex_(out, payload);
		return;
	}
	if (format.kind == ValueKind::Integer) {
		AppendInteger_(out, payload);
		return;
	}
	const std::optional<double> raw = PayloadAsMagnitude_(payload);
	if (!raw) {
		return;
	}
	AppendExportMagnitude(out, *raw, format);
}
} // namespace pmon::lin::msr

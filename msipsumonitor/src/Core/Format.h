#pragma once

// Uniform formatting of numbers, units and time across the GUI. Independent
// of ImGui (CTest tests).
//
//  - missing value (NaN) -> "--" (with the unit), never 0;
//  - decimal separator by language: PL ',', EN '.';
//  - power: 1 decimal below 100 W, then whole watts (like the widget).

#include <cstdint>
#include <string>

namespace Format
{
inline constexpr const char* Missing = "--";

[[nodiscard]] std::string Number(double value, int decimals, char decimalSeparator);
[[nodiscard]] std::string Value(double value, int decimals, const char* unit,
                                char decimalSeparator);
[[nodiscard]] int PowerDecimals(double watts) noexcept;
[[nodiscard]] std::string Power(double watts, char decimalSeparator);
// Signed number (+/-) for differences in the period comparison.
[[nodiscard]] std::string Signed(double value, int decimals, const char* unit,
                                 char decimalSeparator);

// 45 s, 3 min 05 s, 1 h 05 min, 3 d 4 h; negative or NaN -> "--".
[[nodiscard]] std::string Duration(double seconds);

// Local time YYYY-MM-DD HH:MM:SS (or HH:MM:SS with withDate=false);
// 0 → "--".
[[nodiscard]] std::string LocalTime(std::int64_t utcSeconds, bool withDate = true);
// For file names: YYYYMMDD-HHMMSS (local time).
[[nodiscard]] std::string FileStamp(std::int64_t utcSeconds);
} // namespace Format

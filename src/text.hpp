// SPDX-License-Identifier: MIT
//
// Searching and converting text.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace logx {

/// Position of `needle` in `text`, or npos. Much faster than string_view::find when
/// the first letter of the needle is common.
std::size_t find_text(std::string_view text, std::string_view needle);

/// A plain decimal number filling the whole text, such as -12, 0.5 or 1e9.
std::optional<double> parse_number(std::string_view text);

/// Seconds since 1970 for "2026-12-28 10:15:30.250" and the like: a T or a space in the
/// middle, and seconds, fraction and time of day optional. A zone (Z, +05:00) is applied;
/// without one the time is taken as UTC.
std::optional<double> parse_time(std::string_view text);
std::string format_time(double seconds, bool with_date, bool with_seconds);

std::string format_number(double value);
/// 1234567 as "1,234,567".
std::string format_count(std::uint64_t value);

}  // namespace logx

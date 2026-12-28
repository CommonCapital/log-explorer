// SPDX-License-Identifier: MIT
#include "text.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace logx {
namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

/// Reads exactly `count` digits.
bool take_digits(std::string_view& text, std::size_t count, int& out) {
    if (text.size() < count) return false;
    out = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!digit(text[i])) return false;
        out = out * 10 + (text[i] - '0');
    }
    text.remove_prefix(count);
    return true;
}
bool take(std::string_view& text, char c) {
    if (text.empty() || text[0] != c) return false;
    text.remove_prefix(1);
    return true;
}

}  // namespace

std::size_t find_text(std::string_view text, std::string_view needle) {
    if (needle.empty()) return 0;
    if (needle.size() > text.size()) return std::string_view::npos;
    if (needle.size() == 1) return text.find(needle[0]);
    // Compare the first and last letter at 64 positions at once, which compilers turn
    // into vector instructions, and look closer only where both match somewhere.
    constexpr std::size_t block = 64;
    const char first = needle.front(), last = needle.back();
    const std::size_t gap = needle.size() - 1;
    const std::size_t positions = text.size() - gap;
    const char* const data = text.data();
    const auto matches = [&](std::size_t i) {
        return data[i] == first && std::memcmp(data + i, needle.data(), needle.size()) == 0;
    };
    std::size_t i = 0;
    for (; i + block <= positions; i += block) {
        unsigned char any = 0;
        for (std::size_t j = 0; j < block; ++j) {
            any = static_cast<unsigned char>(
                any | (static_cast<unsigned char>(data[i + j] == first) &
                       static_cast<unsigned char>(data[i + j + gap] == last)));
        }
        if (any == 0) continue;
        for (std::size_t j = 0; j < block; ++j) {
            if (matches(i + j)) return i + j;
        }
    }
    for (; i < positions; ++i) {
        if (matches(i)) return i;
    }
    return std::string_view::npos;
}

std::optional<double> parse_number(std::string_view text) {
    std::size_t i = 0;
    const bool negative = !text.empty() && text[0] == '-';
    if (negative || (!text.empty() && text[0] == '+')) ++i;
    std::uint64_t digits = 0;
    int used = 0, exponent = 0;
    bool any = false, exact = true;
    const auto read = [&](int step) {
        for (; i < text.size() && digit(text[i]); ++i) {
            any = true;
            if (used < 18) {
                digits = digits * 10 + static_cast<std::uint64_t>(text[i] - '0');
                if (digits != 0) ++used;
                exponent += step;
            } else {
                exact = false;
            }
        }
    };
    read(0);
    if (i < text.size() && text[i] == '.') {
        ++i;
        read(-1);
    }
    if (!any) return std::nullopt;
    if (i < text.size()) {
        if (text[i] != 'e' && text[i] != 'E') return std::nullopt;
        ++i;
        if (i < text.size() && (text[i] == '-' || text[i] == '+')) ++i;
        if (i == text.size() || !std::all_of(text.begin() + static_cast<std::ptrdiff_t>(i),
                                             text.end(), digit)) {
            return std::nullopt;
        }
        exact = false;
    }
    constexpr std::array<double, 23> powers{1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                            1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                            1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    if (exact && digits <= (std::uint64_t{1} << 53) && exponent >= -22) {
        // Both sides are exact, so the one division rounds correctly.
        const double value =
            static_cast<double>(digits) / powers[static_cast<std::size_t>(-exponent)];
        return negative ? -value : value;
    }
    const double value = std::strtod(std::string(text).c_str(), nullptr);
    if (!std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<double> parse_time(std::string_view text) {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    double fraction = 0;
    if (!take_digits(text, 4, year) || !take(text, '-') || !take_digits(text, 2, month) ||
        !take(text, '-') || !take_digits(text, 2, day)) {
        return std::nullopt;
    }
    const std::chrono::year_month_day date{std::chrono::year(year),
                                           std::chrono::month(static_cast<unsigned>(month)),
                                           std::chrono::day(static_cast<unsigned>(day))};
    if (!date.ok()) return std::nullopt;
    int zone_minutes = 0;
    if (!text.empty()) {
        if (!take(text, 'T') && !take(text, ' ')) return std::nullopt;
        if (!take_digits(text, 2, hour) || !take(text, ':') || !take_digits(text, 2, minute)) {
            return std::nullopt;
        }
        if (take(text, ':') && !take_digits(text, 2, second)) return std::nullopt;
        if (hour > 23 || minute > 59 || second > 60) return std::nullopt;
        if (take(text, '.') || take(text, ',')) {
            for (double unit = 0.1; !text.empty() && digit(text[0]); unit /= 10) {
                fraction += unit * (text[0] - '0');
                text.remove_prefix(1);
            }
        }
        if (!take(text, 'Z') && !text.empty()) {
            const int sign = text[0] == '-' ? -1 : 1;
            int zone_hour = 0, zone_minute = 0;
            if (!take(text, '+') && !take(text, '-')) return std::nullopt;
            if (!take_digits(text, 2, zone_hour)) return std::nullopt;
            (void)take(text, ':');
            if (!text.empty() && !take_digits(text, 2, zone_minute)) return std::nullopt;
            zone_minutes = sign * (zone_hour * 60 + zone_minute);
        }
        if (!text.empty()) return std::nullopt;
    }
    const auto days = std::chrono::sys_days(date).time_since_epoch().count();
    return static_cast<double>(days) * 86400 + (hour * 60 + minute - zone_minutes) * 60 + second +
           fraction;
}

std::string format_time(double seconds, bool with_date, bool with_seconds) {
    const auto whole = static_cast<std::int64_t>(std::floor(seconds));
    const std::int64_t days = whole >= 0 ? whole / 86400 : -((-whole + 86399) / 86400);
    const auto rest = static_cast<int>(whole - days * 86400);
    const std::chrono::year_month_day date{
        std::chrono::sys_days(std::chrono::days(static_cast<int>(days)))};
    std::array<char, 64> out;
    int size = 0;
    if (with_date) {
        size = std::snprintf(out.data(), out.size(), "%04d-%02u-%02u ", static_cast<int>(date.year()),
                             static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
    }
    const auto at = static_cast<std::size_t>(size);
    if (with_seconds) {
        std::snprintf(out.data() + at, out.size() - at, "%02d:%02d:%02d", rest / 3600,
                      rest / 60 % 60, rest % 60);
    } else {
        std::snprintf(out.data() + at, out.size() - at, "%02d:%02d", rest / 3600, rest / 60 % 60);
    }
    return out.data();
}

std::string format_number(double value) {
    std::array<char, 64> out;
    const double size = std::fabs(value);
    const bool whole = size < 1e15 && value == std::floor(value);
    const char* format = whole ? "%.0f" : size >= 1e15 || size < 1e-3 ? "%.4g"
                                      : size >= 1000                 ? "%.1f"
                                      : size >= 10                   ? "%.2f"
                                                                     : "%.4f";
    std::snprintf(out.data(), out.size(), format, value == 0 ? 0.0 : value);
    std::string text = out.data();
    if (text.find('.') != std::string::npos && text.find('e') == std::string::npos) {
        text.erase(text.find_last_not_of('0') + 1);
        if (text.back() == '.') text.pop_back();
    }
    return text;
}

std::string format_count(std::uint64_t value) {
    std::string out = std::to_string(value);
    for (std::size_t i = out.size(); i > 3; i -= 3) out.insert(i - 3, ",");
    return out;
}

}  // namespace logx

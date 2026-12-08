// Converts price text to integer ticks.
// Example, tick 0.01 ({1, 2}): "123.45" -> 123 * 100 + 45 = 12345 ticks.
#pragma once

#include <cstdint>
#include <cstddef>
#include <string_view>
#include <array>
#include <limits>


#include "types.h"

namespace lob {
// Tick size = units / 10^decimals. {1, 2} = 0.01, {5, 2} = 0.05.
struct TickSize {
    std::int64_t units;
    std::uint8_t decimals;
};

//need a constexpr table for powers of 10 up to 10^18
// 10^exp. constexpr = can be computed at compile time. Overflows past 10^18.
constexpr std::int64_t pow10(std::uint8_t exp) {
    std::int64_t result = 1;
    for (std::uint8_t i = 0; i < exp; ++i) {
        result *= 10;
    }
    return result;
}

//result type to see why parsing fails
enum class PriceError : std::uint8_t { Empty, BadChar, NotOnTick, Overflow};

// Either a value (ok) or an error. NOTE: `error` is meaningless when ok is true.
struct ParseResult {
    lob::Price value{};
    PriceError error;
    bool ok{};
};

//parsing in 2 stages
// Stage 1: read integer and decimal digits. Stage 2: scale, check tick, convert.
// Each failure returns its own reason.
constexpr ParseResult parse_price_result(std::string_view s, TickSize tick) noexcept {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    auto fail = [](PriceError e) { return ParseResult{0, e, false}; };
    auto is_digit = [](char c) { return c >= '0' && c <= '9'; };

    if (s.empty()) {
        return fail(PriceError::Empty);
    }

    //check if the first character is a minus sign
    bool negative = false;
    std::size_t i = 0;
    if (s[0] == '-') {
        negative = true;
        i = 1;
    }

    //require at least one integer digit
    if (i >= s.size() || !is_digit(s[i])) {
        return fail(PriceError::BadChar);
    }

    // Build the number digit by digit: "123" -> 1 -> 12 -> 123
    // Check before multiplying so the int64 never overflows (that would be UB).
    std::int64_t integer_part = 0;
    while (i < s.size() && is_digit(s[i])) {
        const std::int64_t d = s[i] - '0';
        if (integer_part > (kMax - d) / 10) {
            return fail(PriceError::Overflow);
        }
        integer_part = integer_part * 10 + d;
        ++i;
    }

    //check for decimal point
    std::int64_t decimal_part = 0;
    if (i < s.size() && s[i] == '.') {
        ++i;
        std::size_t decimal_digits = 0;
        while (i < s.size() && is_digit(s[i]) && decimal_digits < tick.decimals) {
            decimal_part = decimal_part * 10 + (s[i] - '0');
            ++i;
            ++decimal_digits;
        }
        // Pad short decimals: "1.5" with 2 decimals -> 5 * 10 = 50.
        decimal_part *= pow10(static_cast<std::uint8_t>(tick.decimals - decimal_digits));

        // Digits beyond the tick precision are only allowed if they're 0.
        while (i < s.size() && is_digit(s[i])) {
            if (s[i] != '0') {
                return fail(PriceError::NotOnTick);
            }
            ++i;
        }
    }

    //anything left over is junk ("123abc", "1.5x")
    if (i != s.size()) {
        return fail(PriceError::BadChar);
    }

    //scale, checking for overflow first
    const std::int64_t scale = pow10(tick.decimals);
    if (integer_part > (kMax - decimal_part) / scale) {
        return fail(PriceError::Overflow);
    }
    const std::int64_t intscaled = integer_part * scale + decimal_part;

    //the price must be a whole number of ticks
    if (intscaled % tick.units != 0) {
        return fail(PriceError::NotOnTick);
    }

    const std::int64_t ticks = intscaled / tick.units;
    //now apply the sign
    return {negative ? -ticks : ticks, PriceError::Empty, true};
}

// Returns 0 on invalid input (indistinguishable from a real 0 price).
// Use parse_price_result when you need to know why parsing failed.
constexpr std::int64_t parse_price(const char* str, std::size_t len, const TickSize& tick_size) {
    const ParseResult r = parse_price_result(std::string_view(str, len), tick_size);
    return r.ok ? r.value : 0;
}

// Fixed-size buffer so formatting doesn't allocate.
struct PriceString {
    std::array<char, 32> buf{};
    std::size_t len{};
    constexpr std::string_view view() const noexcept {
        return std::string_view(buf.data(), len);
    }
};

// Ticks -> text, e.g. 12345 with {1, 2} -> "123.45", -150 -> "-1.50".
constexpr PriceString format_price(Price ticks, TickSize tick) noexcept {
    PriceString result{};
    std::size_t i = 0;

    // Handle the sign up front, then work with the magnitude.
    // Unsigned negation is well-defined even for INT64_MIN.
    const std::int64_t scaled = ticks * tick.units;
    const bool negative = scaled < 0;
    const std::uint64_t magnitude = negative
        ? 0 - static_cast<std::uint64_t>(scaled)
        : static_cast<std::uint64_t>(scaled);
    if (negative) {
        result.buf[i++] = '-';
    }

    const std::uint64_t scale = static_cast<std::uint64_t>(pow10(tick.decimals));
    std::uint64_t integer_part = magnitude / scale;
    std::uint64_t decimal_part = magnitude % scale;

    //write the integer part: collect digits in reverse, then copy out in order
    char digits[20]{};
    std::size_t n = 0;
    do {
        digits[n++] = static_cast<char>('0' + integer_part % 10);
        integer_part /= 10;
    } while (integer_part > 0);
    while (n > 0) {
        result.buf[i++] = digits[--n];
    }

    //write the decimal part, zero-padded to tick.decimals digits
    if (tick.decimals > 0) {
        result.buf[i++] = '.';
        for (std::size_t d = tick.decimals; d > 0; --d) {
            result.buf[i + d - 1] = static_cast<char>('0' + decimal_part % 10);
            decimal_part /= 10;
        }
        i += tick.decimals;
    }

    result.len = i;
    return result;
}

} // namespace lob

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <utility>

#include "unicode_tables_normalization.hpp"
#include "unicode_tables_properties.hpp"
#include "unicode_tables_types.hpp"

namespace sentinel::detail {

template <std::size_t N>
[[nodiscard]] constexpr bool in_codepoint_ranges(
    const std::array<CodepointRange, N>& ranges,
    std::uint32_t cp) noexcept {
    std::size_t lo = 0;
    std::size_t hi = N;
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (cp < ranges[mid].first) {
            hi = mid;
        } else if (cp > ranges[mid].last) {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr bool is_unicode_letter(std::uint32_t cp) noexcept {
    if (cp < 0x80U) {
        return (cp >= 0x41U && cp <= 0x5AU) || (cp >= 0x61U && cp <= 0x7AU);
    }
    return in_codepoint_ranges(kUnicodeLetterRanges, cp);
}

[[nodiscard]] constexpr bool is_unicode_number(std::uint32_t cp) noexcept {
    if (cp < 0x80U) {
        return cp >= 0x30U && cp <= 0x39U;
    }
    return in_codepoint_ranges(kUnicodeNumberRanges, cp);
}

[[nodiscard]] constexpr bool is_unicode_whitespace(std::uint32_t cp) noexcept {
    if (cp < 0x80U) {
        return cp == 0x20U || (cp >= 0x09U && cp <= 0x0DU);
    }
    return in_codepoint_ranges(kUnicodeWhitespaceRanges, cp);
}

[[nodiscard]] constexpr std::uint8_t unicode_ccc(std::uint32_t cp) noexcept {
    if (cp < 0x300U) {
        return 0;
    }
    std::size_t lo = 0;
    std::size_t hi = kUnicodeCccTable.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (cp < kUnicodeCccTable[mid].key) {
            hi = mid;
        } else if (cp > kUnicodeCccTable[mid].key) {
            lo = mid + 1;
        } else {
            return static_cast<std::uint8_t>(kUnicodeCccTable[mid].value);
        }
    }
    return 0;
}

[[nodiscard]] constexpr std::optional<std::uint32_t> unicode_decomp1(std::uint32_t cp) noexcept {
    std::size_t lo = 0;
    std::size_t hi = kUnicodeDecomp1Table.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (cp < kUnicodeDecomp1Table[mid].key) {
            hi = mid;
        } else if (cp > kUnicodeDecomp1Table[mid].key) {
            lo = mid + 1;
        } else {
            return kUnicodeDecomp1Table[mid].value;
        }
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::optional<std::pair<std::uint32_t, std::uint32_t>> unicode_decomp2(
    std::uint32_t cp) noexcept {
    std::size_t lo = 0;
    std::size_t hi = kUnicodeDecomp2Table.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (cp < kUnicodeDecomp2Table[mid].first) {
            hi = mid;
        } else if (cp > kUnicodeDecomp2Table[mid].first) {
            lo = mid + 1;
        } else {
            return std::pair<std::uint32_t, std::uint32_t>{
                kUnicodeDecomp2Table[mid].second,
                kUnicodeDecomp2Table[mid].third,
            };
        }
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::optional<std::uint32_t> unicode_compose(
    std::uint32_t first,
    std::uint32_t second) noexcept {
    std::size_t lo = 0;
    std::size_t hi = kUnicodeCompTable.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        const auto& e = kUnicodeCompTable[mid];
        if (first < e.first || (first == e.first && second < e.second)) {
            hi = mid;
        } else if (first > e.first || (first == e.first && second > e.second)) {
            lo = mid + 1;
        } else {
            return e.third;
        }
    }
    return std::nullopt;
}

}

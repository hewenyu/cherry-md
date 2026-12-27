#include "sentinel/html/html_parser.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace sentinel::html {

namespace {

void append_utf8_cp(std::string& out, std::uint32_t cp) {
    if (cp == 0U || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        out.append("\xEF\xBF\xBD");
        return;
    }
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | ((cp >> 6U) & 0x1FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | ((cp >> 12U) & 0x0FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | ((cp >> 18U) & 0x07U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

bool decode_named_entity(std::string_view name, std::string& out) {
    if (name == "amp") {
        out.push_back('&');
        return true;
    }
    if (name == "lt") {
        out.push_back('<');
        return true;
    }
    if (name == "gt") {
        out.push_back('>');
        return true;
    }
    if (name == "quot") {
        out.push_back('"');
        return true;
    }
    if (name == "apos") {
        out.push_back('\'');
        return true;
    }
    if (name == "nbsp") {
        out.push_back(' ');
        return true;
    }
    if (name == "mdash") {
        append_utf8_cp(out, 0x2014U);
        return true;
    }
    if (name == "ndash") {
        append_utf8_cp(out, 0x2013U);
        return true;
    }
    if (name == "hellip") {
        append_utf8_cp(out, 0x2026U);
        return true;
    }
    if (name == "ldquo") {
        append_utf8_cp(out, 0x201CU);
        return true;
    }
    if (name == "rdquo") {
        append_utf8_cp(out, 0x201DU);
        return true;
    }
    if (name == "lsquo") {
        append_utf8_cp(out, 0x2018U);
        return true;
    }
    if (name == "rsquo") {
        append_utf8_cp(out, 0x2019U);
        return true;
    }
    if (name == "copy") {
        append_utf8_cp(out, 0x00A9U);
        return true;
    }
    if (name == "yen") {
        append_utf8_cp(out, 0x00A5U);
        return true;
    }
    if (name == "euro") {
        append_utf8_cp(out, 0x20ACU);
        return true;
    }
    return false;
}

bool decode_numeric_entity(std::string_view digits, bool hex, std::string& out) {
    if (digits.empty()) {
        return false;
    }
    std::uint32_t value = 0U;
    bool overflow = false;
    const std::uint32_t base = hex ? 16U : 10U;
    for (const char ch : digits) {
        std::uint32_t d = 0U;
        if (ch >= '0' && ch <= '9') {
            d = static_cast<std::uint32_t>(ch - '0');
        } else if (hex && ch >= 'a' && ch <= 'f') {
            d = static_cast<std::uint32_t>(10 + (ch - 'a'));
        } else if (hex && ch >= 'A' && ch <= 'F') {
            d = static_cast<std::uint32_t>(10 + (ch - 'A'));
        } else {
            return false;
        }
        if (!overflow) {
            if (value > 0x10FFFFU) {
                overflow = true;
            } else {
                value = value * base + d;
                if (value > 0x10FFFFU) {
                    overflow = true;
                }
            }
        }
    }
    append_utf8_cp(out, overflow ? 0x110000U : value);
    return true;
}

}

std::string decode_html_entities(std::string_view raw) {
    if (raw.find('&') == std::string_view::npos) {
        return std::string(raw);
    }
    std::string out;
    out.reserve(raw.size());
    std::size_t i = 0U;
    while (i < raw.size()) {
        if (raw[i] != '&') {
            out.push_back(raw[i++]);
            continue;
        }
        if (i + 1U < raw.size() && raw[i + 1U] == '#') {
            std::size_t j = i + 2U;
            bool hex = false;
            if (j < raw.size() && (raw[j] == 'x' || raw[j] == 'X')) {
                hex = true;
                ++j;
            }
            const std::size_t digits_start = j;
            while (j < raw.size()) {
                const char ch = raw[j];
                const bool is_digit = (ch >= '0' && ch <= '9') ||
                                      (hex && ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')));
                if (!is_digit) {
                    break;
                }
                ++j;
            }
            if (j < raw.size() && raw[j] == ';' && j > digits_start) {
                decode_numeric_entity(raw.substr(digits_start, j - digits_start), hex, out);
                i = j + 1U;
            } else {
                out.append(raw.substr(i, j - i));
                i = j;
            }
            continue;
        }
        const std::size_t rem = raw.size() - i - 1U;
        const std::size_t max_scan = (rem < 32U) ? rem : 32U;
        const std::size_t rel_semi = raw.substr(i + 1U, max_scan).find(';');
        if (rel_semi == std::string_view::npos) {
            out.push_back(raw[i++]);
            continue;
        }
        const std::size_t semi = i + 1U + rel_semi;
        const std::string_view entity = raw.substr(i + 1U, semi - i - 1U);
        if (decode_named_entity(entity, out)) {
            i = semi + 1U;
        } else {
            out.push_back(raw[i++]);
        }
    }
    return out;
}

}

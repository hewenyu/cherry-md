#include "sentinel/html/html_trace.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace sentinel::html {

namespace {

bool is_cjk_cp(std::uint32_t cp) noexcept {
    return (cp >= 0x4E00U && cp <= 0x9FFFU) ||
           (cp >= 0x3400U && cp <= 0x4DBFU) ||
           (cp >= 0x3040U && cp <= 0x30FFU) ||
           (cp >= 0xAC00U && cp <= 0xD7AFU);
}

}

std::size_t estimate_token_count(std::string_view text) noexcept {
    std::size_t cjk_tokens = 0U;
    std::size_t non_cjk_bytes = 0U;
    std::size_t i = 0U;
    while (i < text.size()) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        std::uint32_t cp = b0;
        std::size_t adv = 1U;
        if ((b0 & 0x80U) == 0U) {
            cp = b0;
            adv = 1U;
        } else if ((b0 & 0xE0U) == 0xC0U && i + 1U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU);
            adv = 2U;
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU);
            adv = 3U;
        } else if ((b0 & 0xF8U) == 0xF0U && i + 3U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 12U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 3U]) & 0x3FU);
            adv = 4U;
        }
        if (is_cjk_cp(cp)) {
            ++cjk_tokens;
        } else {
            non_cjk_bytes += adv;
        }
        i += adv;
    }
    return cjk_tokens + (non_cjk_bytes + 3U) / 4U;
}

TokenSavingsStats compute_token_savings(
    std::string_view raw_html,
    std::string_view clean_markdown) noexcept {
    TokenSavingsStats stats;
    stats.raw_html_bytes = raw_html.size();
    stats.raw_estimated_tokens = estimate_token_count(raw_html);
    stats.clean_markdown_bytes = clean_markdown.size();
    stats.clean_estimated_tokens = estimate_token_count(clean_markdown);
    if (stats.raw_estimated_tokens == 0U ||
        stats.clean_estimated_tokens >= stats.raw_estimated_tokens) {
        stats.token_savings_ratio = 0.0;
    } else {
        const double ratio = 1.0 - (static_cast<double>(stats.clean_estimated_tokens) /
                                    static_cast<double>(stats.raw_estimated_tokens));
        stats.token_savings_ratio = std::clamp(ratio, 0.0, 1.0);
    }
    return stats;
}

std::string utf8_safe_preview(std::string_view text, std::size_t max_chars) {
    if (text.empty() || max_chars == 0U) {
        return {};
    }
    std::string out;
    out.reserve(std::min<std::size_t>(text.size(), max_chars * 3U + 4U));
    std::size_t chars = 0U;
    std::size_t i = 0U;
    bool prev_sp = false;
    bool truncated = false;
    while (i < text.size()) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        std::size_t adv = 1U;
        if ((b0 & 0x80U) == 0U) {
            adv = 1U;
        } else if ((b0 & 0xE0U) == 0xC0U && i + 1U < text.size()) {
            adv = 2U;
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2U < text.size()) {
            adv = 3U;
        } else if ((b0 & 0xF8U) == 0xF0U && i + 3U < text.size()) {
            adv = 4U;
        }
        if (adv == 1U && (b0 == ' ' || b0 == '\t' || b0 == '\n' || b0 == '\r')) {
            if (!out.empty() && !prev_sp) {
                if (chars >= max_chars) {
                    truncated = true;
                    break;
                }
                out.push_back(' ');
                ++chars;
                prev_sp = true;
            }
            i += 1U;
            continue;
        }
        if (chars >= max_chars) {
            truncated = true;
            break;
        }
        out.append(text.substr(i, adv));
        ++chars;
        prev_sp = false;
        i += adv;
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    if (truncated) {
        out.append("...");
    }
    return out;
}

std::string html_escape_attr(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw) {
        switch (ch) {
            case '&': out.append("&amp;"); break;
            case '"': out.append("&quot;"); break;
            case '\'': out.append("&#39;"); break;
            case '<': out.append("&lt;"); break;
            case '>': out.append("&gt;"); break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

}

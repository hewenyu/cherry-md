#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "sentinel/html/html_parser.hpp"

namespace sentinel::html {

struct TokenSavingsStats {
    std::size_t raw_html_bytes{0U};
    std::size_t raw_estimated_tokens{0U};
    std::size_t clean_markdown_bytes{0U};
    std::size_t clean_estimated_tokens{0U};
    double token_savings_ratio{0.0};
};

struct HtmlTraceEntry {
    std::uint32_t block_index{0U};
    bool kept{false};
    HtmlTagKind tag{HtmlTagKind::p};
    std::string dom_path{};
    std::size_t raw_byte_offset{0U};
    std::size_t raw_byte_end{0U};
    std::string predicted_role{};
    float confidence{0.0F};
    std::string reason{};
    std::string preview_text{};
};

[[nodiscard]] std::size_t estimate_token_count(std::string_view text) noexcept;

[[nodiscard]] TokenSavingsStats compute_token_savings(
    std::string_view raw_html,
    std::string_view clean_markdown) noexcept;

[[nodiscard]] std::string utf8_safe_preview(
    std::string_view text,
    std::size_t max_chars = 140U);

[[nodiscard]] std::string html_escape_attr(std::string_view raw);

[[nodiscard]] std::string render_annotated_html_snapshot(
    std::string_view raw_html,
    std::string_view effective_base_url,
    std::span<const HtmlTraceEntry> trace);

}

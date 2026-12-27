#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sentinel/html/html_parser.hpp"

namespace sentinel::html::detail {

[[nodiscard]] bool ascii_iequals(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] bool contains_ci(std::string_view haystack, std::string_view needle) noexcept;

[[nodiscard]] std::size_t find_tag_end(std::string_view html, std::size_t from) noexcept;
[[nodiscard]] std::size_t find_closing_raw_tag(
    std::string_view html,
    std::size_t from,
    std::string_view tag) noexcept;
enum class ForeignNs : std::uint8_t {
    Html = 0U,
    Svg = 1U,
    Math = 2U,
    MathTextIntegration = 3U,
    MathAnnotationXml = 4U,
};

struct ForeignStackEntry {
    std::string tag{};
    ForeignNs own_ns{ForeignNs::Html};
    ForeignNs child_ns{ForeignNs::Html};
};

[[nodiscard]] bool is_html_encoding_value(std::string_view val);
[[nodiscard]] std::string_view extract_attr_value(
    std::string_view attr_blob,
    std::string_view target_key) noexcept;
[[nodiscard]] std::pair<ForeignNs, ForeignNs> resolve_element_namespaces(
    ForeignNs parent_child_ns,
    std::string_view lower_tag,
    std::string_view raw_encoding_attr);

[[nodiscard]] std::size_t skip_nested_element(
    std::string_view html,
    std::size_t from,
    std::string_view tag);

struct SubTagInfo {
    std::string_view raw_name{};
    std::string_view cls{};
    std::string_view data_lang{};
    std::string_view data_language{};
    std::string_view colspan{};
    bool self_closing{false};
};

[[nodiscard]] SubTagInfo parse_sub_start_tag(std::string_view raw_inner) noexcept;
[[nodiscard]] bool has_exact_css_class(
    std::string_view cls,
    std::span<const std::string_view> targets) noexcept;
[[nodiscard]] bool is_gutter_class(std::string_view cls) noexcept;
[[nodiscard]] std::string trim_code_blank_lines(std::string_view raw);

[[nodiscard]] bool is_html_void_tag(std::string_view lower_tag) noexcept;
[[nodiscard]] bool is_safe_trace_span_inline_tag(std::string_view lower_tag) noexcept;
[[nodiscard]] bool is_safe_trace_span_void_tag(std::string_view lower_tag) noexcept;
[[nodiscard]] bool is_unsafe_foreign_trace_tag(std::string_view lower_tag) noexcept;
[[nodiscard]] bool is_void_tag(std::string_view tag) noexcept;
[[nodiscard]] bool is_non_self_closing_html_tag(std::string_view tag) noexcept;
[[nodiscard]] bool is_nestable_noise_tag(std::string_view tag) noexcept;
[[nodiscard]] HtmlTagKind classify_tag(std::string_view tag) noexcept;
[[nodiscard]] bool is_block_boundary_tag(std::string_view tag) noexcept;
[[nodiscard]] bool matches_boiler_hint(std::string_view cls_or_id) noexcept;
[[nodiscard]] bool matches_content_hint(std::string_view cls_or_id) noexcept;
[[nodiscard]] bool matches_price_hint(std::string_view cls_or_id) noexcept;
[[nodiscard]] bool matches_cart_hint(std::string_view cls_or_id) noexcept;
[[nodiscard]] bool looks_like_http_url(std::string_view s) noexcept;
[[nodiscard]] bool is_meta_author_key(std::string_view key) noexcept;
[[nodiscard]] bool is_meta_date_key(std::string_view key) noexcept;

void compute_text_stats(
    std::string_view text,
    std::size_t& char_count,
    std::size_t& cjk_count,
    std::size_t& ascii_words,
    std::size_t& punct_count) noexcept;

[[nodiscard]] std::size_t count_non_ws_codepoints(std::string_view text) noexcept;
[[nodiscard]] std::string normalize_whitespace(std::string_view input, bool preserve_newlines);
[[nodiscard]] std::vector<std::string> tokenize_class_and_id(
    std::string_view cls,
    std::string_view id);

}

#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "sentinel/html/html_parser.hpp"

namespace sentinel::html::detail {

struct ParsedAttrs {
    std::string_view name{};
    std::string_view property{};
    std::string_view content{};
    std::string_view rel{};
    std::string_view href{};
    std::string_view datetime{};
    std::string_view type{};
    std::string_view cls{};
    std::string_view id{};
    std::string_view role{};
    std::string_view aria_label{};
    std::string_view title_attr{};
    std::string_view itemprop{};
    std::string_view src{};
    std::string_view srcset{};
    std::string_view alt{};
    std::string_view width{};
    std::string_view height{};
    std::string_view data_lang{};
    std::string_view data_language{};
    std::string_view data_original{};
    std::string_view data_lazy_src{};
    std::string_view data_src{};
    std::string_view data_actualsrc{};
    std::string_view data_echo{};
    std::string_view data_url{};
    std::string_view data_lazyload{};
    std::string_view data_srcset{};
    std::string_view encoding{};
};

struct ParsedStartTag {
    std::string_view raw_name{};
    bool self_closing{false};
};

[[nodiscard]] bool parse_start_tag_attrs(
    std::string_view attr_blob,
    ParsedAttrs* out) noexcept;

[[nodiscard]] ParsedStartTag parse_start_tag(
    std::string_view raw_inner,
    ParsedAttrs* attrs_out) noexcept;

void compute_extra_lexical_stats(
    std::string_view text,
    std::size_t& digit_count,
    std::size_t& uppercase_count,
    std::size_t& newline_count) noexcept;

void parse_w3c_rel_tokens(
    std::string_view rel,
    bool& has_rel_prev,
    bool& has_rel_next,
    bool& has_rel_toc) noexcept;

[[nodiscard]] bool urls_have_same_origin(
    std::string_view base_url,
    std::string_view target_url) noexcept;

void finalize_dom_topology(
    ParsedHtmlDocument& doc,
    const std::vector<std::vector<std::uint32_t>>& block_ancestor_paths);

}

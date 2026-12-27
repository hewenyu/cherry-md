#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "sentinel/html/html_media_links.hpp"

namespace sentinel::html {

enum class HtmlTagKind : std::uint8_t {
    unknown = 0,
    h1,
    h2,
    h3,
    h4,
    h5,
    h6,
    p,
    article,
    section,
    li,
    pre,
    code,
    blockquote,
    table,
    td,
    th,
    div,
    span,
};

struct HtmlMetadata {
    std::string title{};
    std::string og_title{};
    std::string author{};
    std::string published_at{};
    std::string description{};
    std::string canonical_url{};
    std::string base_href{};
    std::string site_name{};
    std::string json_ld_headline{};
    std::string json_ld_author{};
    std::string json_ld_published_at{};
    bool json_ld_headline_from_article{false};
    bool json_ld_author_from_article{false};
    bool json_ld_published_at_from_article{false};
    bool author_from_json_ld{false};
    bool published_at_from_json_ld{false};
    bool has_json_ld{false};
    bool has_json_ld_article{false};
    bool has_json_ld_product{false};
    bool has_og_article{false};
    bool has_og_product{false};
    std::size_t form_count{0U};
    std::size_t script_count{0U};
    std::size_t nav_count{0U};
    std::size_t price_marker_count{0U};
    std::size_t add_to_cart_marker_count{0U};
};

struct HtmlBlock {
    HtmlTagKind tag{HtmlTagKind::p};
    std::uint16_t dom_depth{0U};
    std::uint32_t block_index{0U};
    std::uint32_t sibling_index{0U};
    std::uint32_t parent_tag_hash{0U};
    std::uint32_t parent_node_id{0U};
    std::vector<std::uint32_t> ancestor_node_ids{};
    std::uint32_t parent_child_block_count{1U};
    std::uint16_t lca_jump_prev{0U};
    std::uint16_t lca_jump_next{0U};
    bool same_parent_prev{false};
    bool same_parent_next{false};
    std::string text{};
    std::string code_language{};
    std::size_t raw_byte_offset{0U};
    std::size_t raw_byte_end{0U};
    std::string dom_path{};
    std::vector<std::string> class_tokens{};
    std::size_t byte_len{0U};
    std::size_t char_count{0U};
    std::size_t cjk_char_count{0U};
    std::size_t ascii_word_count{0U};
    std::size_t digit_count{0U};
    std::size_t uppercase_count{0U};
    std::size_t newline_count{0U};
    std::size_t link_char_count{0U};
    std::size_t punctuation_count{0U};
    float link_text_ratio{0.0F};
    float title_overlap_ratio{0.0F};
    bool in_article_tag{false};
    bool in_main_tag{false};
    bool in_nav_or_aside{false};
    bool in_header_or_footer{false};
    bool has_boiler_class{false};
    bool has_content_class{false};
    bool has_date_pattern{false};
    bool has_byline_cue{false};
    bool has_tail_boiler_cue{false};
};

struct ParsedHtmlDocument {
    HtmlMetadata metadata{};
    std::vector<HtmlBlock> blocks{};
    std::vector<HtmlImage> images{};
    std::vector<HtmlLink> links{};
    std::string source_url{};
    std::string effective_base_url{};
    std::size_t raw_bytes{0U};
    std::size_t total_text_chars{0U};
    std::size_t total_cjk_chars{0U};
    std::size_t total_ascii_words{0U};
    std::string detected_language{"unknown"};
};

[[nodiscard]] std::string decode_html_entities(std::string_view raw);
[[nodiscard]] std::string_view tag_kind_name(HtmlTagKind kind) noexcept;
void parse_json_ld_metadata(std::string_view raw_json, HtmlMetadata& meta);
[[nodiscard]] ParsedHtmlDocument parse_html_document(
    std::string_view html,
    std::string_view source_url = {});

}

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "sentinel/html/html_media_links.hpp"
#include "sentinel/html/html_parser.hpp"

namespace sentinel::html {

enum class CherryItemKind : std::uint8_t {
    heading = 0,
    prose,
    list_item,
    blockquote,
    code_block,
    data_table,
    figure_or_image,
    demo_block,
    math_block,
    horizontal_rule,
};

struct CherryListLevel {
    bool ordered{false};
    std::uint32_t start{1U};
    std::uint32_t ordinal{1U};
    std::uint32_t list_node_id{0U};
    std::uint32_t li_node_id{0U};
};

enum class CherryContainerKind : std::uint8_t {
    ul = 0,
    ol,
    dl,
    details,
    blockquote,
    figure,
};

struct CherryContainerFrame {
    CherryContainerKind kind{CherryContainerKind::ul};
    std::uint32_t node_id{0U};
    std::uint32_t sub_slot_id{0U};
    std::uint32_t start{1U};
    std::uint32_t ordinal{1U};
};

struct CherryCandidateItem {
    std::uint32_t item_index{0U};
    CherryItemKind kind{CherryItemKind::prose};
    HtmlTagKind tag{HtmlTagKind::p};
    std::uint8_t heading_level{0U};
    std::uint16_t dom_depth{0U};
    std::uint32_t sibling_index{0U};
    std::uint32_t parent_node_id{0U};
    std::uint32_t parent_tag_hash{0U};
    std::uint32_t parent_child_item_count{1U};
    std::uint16_t lca_jump_prev{0U};
    std::uint16_t lca_jump_next{0U};
    bool same_parent_prev{false};
    bool same_parent_next{false};
    std::vector<std::uint32_t> ancestor_node_ids{};
    std::string dom_path{};
    std::vector<std::string> class_tokens{};
    std::size_t raw_byte_offset{0U};
    std::size_t raw_byte_end{0U};
    std::string plain_text{};
    std::string clean_inner_html{};
    std::string code_language{};
    std::string caption{};
    std::vector<CherryListLevel> list_stack{};
    std::vector<CherryContainerFrame> container_stack{};
    std::vector<HtmlImage> images{};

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
    bool has_comment_class{false};
    bool has_date_pattern{false};
    bool has_byline_cue{false};
    bool has_tail_boiler_cue{false};
    bool has_math{false};
    bool has_visual_media{false};
    bool is_ad_or_tracker_media{false};
    std::string semantic_tag{};
    std::uint32_t dl_node_id{0U};
    std::uint32_t dd_node_id{0U};
    std::uint32_t details_node_id{0U};
};

struct CherryDomDocument {
    HtmlMetadata metadata{};
    std::vector<CherryCandidateItem> items{};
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

[[nodiscard]] bool is_inline_style_hidden(
    std::string_view style_attr,
    bool has_visible_media = false) noexcept;

[[nodiscard]] CherryDomDocument parse_cherry_dom_tree(
    std::string_view html,
    std::string_view source_url = {});

[[nodiscard]] HtmlNavigation extract_validated_navigation(const CherryDomDocument& doc);

[[nodiscard]] std::string extract_cherry_main_html(
    const CherryDomDocument& doc,
    std::span<const std::uint8_t> keep_mask,
    std::size_t skip_title_item_idx = static_cast<std::size_t>(-1));

}

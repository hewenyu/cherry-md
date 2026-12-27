#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sentinel::html {

struct HtmlImage {
    std::string resolved_url{};
    std::string alt{};
    std::uint32_t width{0U};
    std::uint32_t height{0U};
    bool is_lazy_loaded{false};
    bool is_tracker_or_placeholder{false};
    bool is_data_uri{false};
    std::size_t raw_byte_offset{0U};
    std::size_t raw_byte_end{0U};
    std::uint16_t dom_depth{0U};
    std::uint32_t parent_node_id{0U};
    std::uint32_t anchor_block_index{0U};
    std::string dom_path{};
    std::vector<std::string> class_tokens{};
    bool in_article_tag{false};
    bool in_main_tag{false};
    bool in_nav_or_aside{false};
    bool in_header_or_footer{false};
    bool has_ad_hint{false};
};

struct HtmlLink {
    std::string resolved_url{};
    std::string text{};
    std::string rel{};
    std::size_t raw_byte_offset{0U};
    std::size_t raw_byte_end{0U};
    std::uint16_t dom_depth{0U};
    std::uint32_t parent_node_id{0U};
    std::uint32_t anchor_block_index{0U};
    std::string dom_path{};
    std::vector<std::string> class_tokens{};
    bool in_nav_or_aside{false};
    bool from_head_link_tag{false};
    bool same_origin{false};
    bool has_rel_prev{false};
    bool has_rel_next{false};
    bool has_rel_toc{false};
    bool is_prev_cue{false};
    bool is_next_cue{false};
    bool is_toc_cue{false};
    bool has_ad_hint{false};
};

struct HtmlNavigation {
    std::string prev_url{};
    std::string next_url{};
    std::string toc_url{};
};

struct RawImgAttrs {
    std::string_view src{};
    std::string_view srcset{};
    std::string_view data_original{};
    std::string_view data_lazy_src{};
    std::string_view data_src{};
    std::string_view data_actualsrc{};
    std::string_view data_echo{};
    std::string_view data_url{};
    std::string_view data_lazyload{};
    std::string_view data_srcset{};
    std::string_view picture_srcset{};
    std::string_view alt{};
    std::string_view width{};
    std::string_view height{};
    std::string_view cls{};
    std::string_view id{};
};

[[nodiscard]] std::string resolve_html_url(
    std::string_view base_url,
    std::string_view raw_ref);

[[nodiscard]] std::string select_best_srcset_candidate(std::string_view srcset);

[[nodiscard]] bool is_placeholder_or_tracker_image_url(
    std::string_view raw_ref,
    std::uint32_t width,
    std::uint32_t height) noexcept;

[[nodiscard]] bool has_image_or_link_ad_hint(
    std::string_view cls,
    std::string_view id,
    std::string_view rel,
    std::string_view href_or_src,
    std::string_view text) noexcept;

void classify_link_navigation_cues(
    std::string_view text,
    std::string_view rel,
    bool& is_prev,
    bool& is_next,
    bool& is_toc,
    std::string_view href = {}) noexcept;

[[nodiscard]] HtmlImage build_html_image(
    const RawImgAttrs& attrs,
    std::string_view effective_base_url,
    std::size_t raw_byte_offset,
    std::size_t raw_byte_end,
    std::uint16_t dom_depth,
    std::string dom_path,
    bool in_article,
    bool in_main,
    bool in_nav_aside,
    bool in_header_footer);

[[nodiscard]] HtmlNavigation extract_document_navigation(const std::vector<HtmlLink>& links);

}

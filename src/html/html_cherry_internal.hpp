#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "sentinel/html/html_cherry_dom.hpp"
#include "html_topology.hpp"

namespace sentinel::html::detail {

struct CherryTagAttrs {
    ParsedAttrs base{};
    std::string_view style{};
    std::string_view hidden{};
    bool has_hidden{false};
    std::string_view aria_hidden{};
    std::string_view aria_modal{};
    bool has_open{false};
    std::string_view start{};
    std::string_view value{};
    std::string_view colspan{};
    std::string_view rowspan{};
    std::string_view data_latex{};
    std::string_view data_tex{};
    std::string_view alttext{};
    std::string_view display{};
    std::string_view data_sentinel_math{};
};

struct CherryStartTag {
    std::string_view raw_name{};
    bool self_closing{false};
};

[[nodiscard]] CherryStartTag parse_cherry_start_tag(
    std::string_view raw_inner,
    CherryTagAttrs* attrs_out) noexcept;

[[nodiscard]] std::string escape_html_text(std::string_view text);
[[nodiscard]] std::string escape_html_attr(std::string_view text);

[[nodiscard]] std::string sanitize_html_url(
    std::string_view raw_url,
    std::string_view base_url,
    bool allow_mailto_tel);

[[nodiscard]] bool is_tiny_ui_icon_image(
    const HtmlImage& img,
    std::string_view cls,
    std::string_view id) noexcept;

[[nodiscard]] bool is_valid_content_image(
    const HtmlImage& img,
    std::string_view cls,
    std::string_view id) noexcept;

[[nodiscard]] bool is_allowed_demo_iframe_url(std::string_view resolved_url) noexcept;
[[nodiscard]] bool has_demo_box_class(std::string_view cls, std::string_view id) noexcept;
[[nodiscard]] bool has_inline_grid_or_flex_display(std::string_view style_attr) noexcept;
[[nodiscard]] bool has_admonition_class(std::string_view cls, std::string_view id) noexcept;
[[nodiscard]] bool is_admonition_callout_tag(std::string_view lower_tag) noexcept;
[[nodiscard]] bool is_admonition_callout_candidate(
    std::string_view lower_tag,
    std::string_view cls,
    std::string_view id) noexcept;
[[nodiscard]] bool is_layout_wrapper_tag(std::string_view tag) noexcept;
[[nodiscard]] constexpr bool is_cherry_dropped_subtree_tag(std::string_view tag) noexcept {
    return tag == "script" || tag == "style" || tag == "noscript" || tag == "template" ||
           tag == "object" || tag == "embed" || tag == "applet" || tag == "canvas" ||
           tag == "svg" || tag == "select" || tag == "datalist" || tag == "button";
}
[[nodiscard]] bool has_comment_class_hint(std::string_view cls, std::string_view id) noexcept;
[[nodiscard]] bool is_math_container_tag(std::string_view lower_tag, std::string_view cls) noexcept;
[[nodiscard]] bool is_display_math_container(
    std::string_view lower_tag,
    std::string_view cls,
    std::string_view display_attr) noexcept;
[[nodiscard]] bool is_permalink_only_text(std::string_view text) noexcept;
[[nodiscard]] bool is_element_hidden(
    std::string_view lower_tag,
    const CherryTagAttrs& attrs,
    bool in_article_or_main,
    bool has_visible_media) noexcept;
[[nodiscard]] bool is_math_element_hidden(const CherryTagAttrs& attrs) noexcept;
[[nodiscard]] bool try_skip_hidden_or_dropped_tag(
    std::string_view frag,
    std::string_view raw_inner,
    bool in_article_or_main,
    std::size_t& pos);
[[nodiscard]] bool fragment_contains_media_tag(std::string_view frag) noexcept;
[[nodiscard]] bool fragment_contains_major_layout_tag(std::string_view frag) noexcept;
[[nodiscard]] bool fragment_contains_layout_wrapper_tag(
    std::string_view frag,
    bool in_article_or_main = false);
[[nodiscard]] bool fragment_contains_figure_block_tag(std::string_view frag) noexcept;

[[nodiscard]] std::size_t find_inner_end_before_close(
    std::string_view html,
    std::size_t inner_start,
    std::size_t close_end) noexcept;

[[nodiscard]] std::string strip_html_tags_to_text(std::string_view frag);

[[nodiscard]] std::string extract_math_tex(
    std::string_view frag,
    std::string_view attr_alttext,
    std::string_view attr_data_latex,
    std::string_view attr_data_tex,
    std::string_view attr_display,
    bool& is_display_out);

struct SanitizedFragmentResult {
    std::string clean_html{};
    std::string plain_text{};
    std::vector<HtmlImage> images{};
    std::vector<HtmlLink> links{};
    std::size_t link_char_count{0U};
    bool has_math{false};
};

struct FragmentContext {
    std::string_view effective_base_url{};
    std::uint16_t base_depth{0U};
    std::uint32_t parent_node_id{0U};
    std::uint32_t anchor_item_index{0U};
    std::string dom_path_prefix{};
    bool in_article{false};
    bool in_main{false};
    bool in_nav_aside{false};
    bool in_header_footer{false};
    bool in_heading{false};
    bool allow_block_p{false};
    bool cell_block_br{false};
    bool allow_demo_iframe{false};
};

[[nodiscard]] SanitizedFragmentResult sanitize_html_fragment(
    std::string_view frag,
    std::size_t frag_base_offset,
    const FragmentContext& ctx);

[[nodiscard]] SanitizedFragmentResult sanitize_data_table_fragment(
    std::string_view table_inner,
    std::size_t table_base_offset,
    const FragmentContext& ctx);

void finalize_cherry_dom_topology(
    CherryDomDocument& doc,
    const std::vector<std::vector<std::uint32_t>>& item_ancestor_paths);

}

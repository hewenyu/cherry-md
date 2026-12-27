#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sentinel::html::detail {

struct MdNode {
    bool is_text{false};
    std::string tag{};
    std::string text{};
    std::vector<std::pair<std::string, std::string>> attrs{};
    std::vector<MdNode> children{};
    std::size_t raw_after_open{std::string_view::npos};

    [[nodiscard]] std::string_view attr(std::string_view key) const noexcept {
        for (const auto& [k, v] : attrs) {
            if (k == key) return v;
        }
        return {};
    }

    [[nodiscard]] bool has_attr(std::string_view key) const noexcept {
        for (const auto& [k, v] : attrs) {
            if (k == key) return true;
        }
        return false;
    }
};

struct MdRenderState {
    std::string_view raw_html{};
    std::string_view base_url{};
    std::string normalized_title{};
    bool dedup_first_h1{false};
    bool saw_first_block{false};
    bool in_table_cell{false};
    bool in_heading{false};
    bool in_link{false};
    bool in_strong{false};
    bool in_em{false};
    bool in_del{false};
    bool in_figure_body{false};
    std::string_view figure_fallback_alt{};
    bool figure_captured_orig_alt{false};
    std::string figure_first_orig_alt{};
    bool saw_rendered_media{false};
    std::string replacement_front_title{};
};

struct InlineRenderResult {
    bool starts_with_break{false};
    bool ends_with_break{false};
    std::vector<std::string> segments{};
};

[[nodiscard]] InlineRenderResult render_inline_node_split(const MdNode& node, MdRenderState& st);
[[nodiscard]] InlineRenderResult render_inline_children_split(const MdNode& node, MdRenderState& st);
[[nodiscard]] std::string join_inline_result(
    const InlineRenderResult& res,
    bool in_table_cell = false);
[[nodiscard]] std::string render_inline_node(const MdNode& node, MdRenderState& st);
[[nodiscard]] std::string render_inline_children(const MdNode& node, MdRenderState& st);

[[nodiscard]] bool is_md_block_tag(std::string_view tag) noexcept;
[[nodiscard]] MdNode parse_html_to_ast(std::string_view html, std::string_view base_url = {});

[[nodiscard]] std::string escape_md_url(std::string_view url);
[[nodiscard]] std::string escape_md_alt(std::string_view text);
[[nodiscard]] std::string escape_md_link_text(std::string_view text);
[[nodiscard]] std::string collapse_inline_ws(std::string_view raw);
[[nodiscard]] std::string trim_spaces_only(std::string_view sv);
[[nodiscard]] std::string trim_newlines_and_spaces(std::string_view sv);
[[nodiscard]] std::size_t find_consecutive_br_run_end(
    const std::vector<MdNode>& children,
    std::size_t br_idx) noexcept;
[[nodiscard]] bool node_is_pure_image_or_picture(const MdNode& node) noexcept;
[[nodiscard]] bool node_contains_block_child(const MdNode& node) noexcept;
[[nodiscard]] bool node_contains_layout_wrapper_tag(const MdNode& node) noexcept;
[[nodiscard]] std::string collect_raw_text(const MdNode& node);
[[nodiscard]] std::string collect_plain_text(const MdNode& node);
[[nodiscard]] std::string resolve_img_node_url(
    const MdNode& img_node,
    std::string_view picture_srcset,
    std::string_view base_url);
[[nodiscard]] std::string find_picture_srcset(const MdNode& pic_node);
[[nodiscard]] const MdNode* find_first_img_child(const MdNode& node) noexcept;
[[nodiscard]] bool node_contains_renderable_media(
    const MdNode& node,
    std::string_view base_url);
void append_heading_visible_raw(
    const MdNode& node,
    std::string_view base_url,
    std::string& out);
[[nodiscard]] std::string render_pre_block_node(const MdNode& node);
[[nodiscard]] bool try_render_code_gutter_table(
    const MdNode& table_node,
    std::string_view raw_html,
    std::string_view parent_cls,
    std::string& fenced_out);
[[nodiscard]] std::string normalize_heading_compare_text(std::string_view raw);
[[nodiscard]] std::string escape_gfm_table_pipes(std::string_view cell);
[[nodiscard]] std::string indent_multiline_block(
    std::string_view block,
    std::string_view prefix,
    bool indent_first);
[[nodiscard]] std::string prefix_blockquote(std::string_view body);
[[nodiscard]] std::string collapse_blank_lines_text(std::string_view raw);

}

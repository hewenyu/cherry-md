#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "html_cherry_internal.hpp"
#include "html_scan_utils.hpp"
#include "sentinel/html/html_cherry_dom.hpp"

namespace sentinel::html::detail {

struct CherryDomNode {
    std::uint32_t node_id{0U};
    std::string tag{};
    HtmlTagKind kind{HtmlTagKind::unknown};
    ForeignNs child_ns{ForeignNs::Html};
    std::size_t open_lt{0U};
    bool boiler_hint{false};
    bool content_hint{false};
    bool comment_hint{false};
    std::uint32_t child_item_count{0U};
    std::vector<std::string> class_tokens{};
    std::string raw_cls{};
    std::string clean_inline_tag{};
    std::string clean_inline_href{};
    bool opened_link{false};
    bool opened_list{false};
    bool is_admonition_quote{false};
};

struct ActiveListState {
    bool ordered{false};
    std::uint32_t start{1U};
    std::uint32_t next_ordinal{1U};
    std::uint32_t current_ordinal{1U};
    std::uint32_t list_node_id{0U};
    std::uint32_t current_li_node_id{0U};
};

struct ActiveCherryLink {
    std::size_t open_lt{0U};
    std::string resolved_href{};
    std::string rel{};
    std::string cls{};
    std::string id{};
    std::string accessible_label{};
    std::uint16_t dom_depth{0U};
    std::uint32_t parent_node_id{0U};
    std::uint32_t anchor_item_index{0U};
    std::string dom_path{};
    std::vector<std::string> class_tokens{};
    bool in_nav_or_aside{false};
    std::string text_buf{};
};

struct EmitItemSpec {
    CherryItemKind kind{CherryItemKind::prose};
    HtmlTagKind tag{HtmlTagKind::p};
    std::string plain{};
    std::string clean_html{};
    std::string code_lang{};
    std::string caption{};
    std::vector<CherryListLevel> lstack{};
    std::vector<CherryContainerFrame> cstack{};
    std::vector<HtmlImage> imgs{};
    bool has_math{false};
    std::size_t raw_start{0U};
    std::size_t raw_end{0U};
    std::size_t link_chars{0U};
    std::string_view leaf_tag{};
    std::vector<std::string> leaf_cls{};
    bool leaf_boiler{false};
    bool leaf_content{false};
    bool leaf_comment{false};
};

class CherryDomParser {
public:
    CherryDomParser(std::string_view html_in, std::string_view source_url_in);
    CherryDomDocument parse();

private:
    std::string_view html{};
    std::string_view source_url{};
    CherryDomDocument doc{};

    std::vector<CherryDomNode> stack{};
    std::vector<ActiveListState> list_states{};
    std::vector<ActiveCherryLink> active_links{};
    std::vector<std::vector<std::uint32_t>> item_ancestor_paths{};
    std::uint32_t next_node_id{1U};
    std::uint32_t root_child_items{0U};

    int article_depth{0};
    int main_depth{0};
    int nav_aside_depth{0};
    int header_footer_depth{0};
    int boiler_depth{0};
    int content_depth{0};
    int comment_depth{0};
    int link_depth{0};
    int picture_depth{0};
    std::string pending_picture_srcset{};

    std::string cur_plain{};
    std::string cur_clean_html{};
    std::string cur_link_text{};
    std::vector<std::string> cur_open_inline_tags{};
    std::vector<HtmlImage> cur_images{};
    std::vector<CherryListLevel> cur_list_stack{};
    std::vector<CherryContainerFrame> cur_container_stack{};
    bool cur_has_math{false};
    bool cur_run_started{false};
    std::size_t cur_start{0U};
    std::size_t cur_end{0U};

    [[nodiscard]] HtmlTagKind current_enclosing_tag() const noexcept;
    [[nodiscard]] bool in_heading_now() const noexcept;
    [[nodiscard]] bool in_list_item_now() const noexcept;
    [[nodiscard]] bool has_active_inline_ancestor() const noexcept;
    [[nodiscard]] std::string current_semantic_tag() const;
    [[nodiscard]] std::vector<CherryListLevel> snapshot_list_stack() const;
    [[nodiscard]] std::vector<CherryContainerFrame> snapshot_container_stack() const;
    [[nodiscard]] std::string build_dom_path(
        std::string_view leaf_tag = {},
        std::string_view leaf_first_cls = {}) const;
    [[nodiscard]] FragmentContext make_frag_context(
        std::string_view leaf_tag = {},
        std::string_view leaf_cls = {}) const;

    void emit_item(EmitItemSpec spec);
    void begin_current_run(std::size_t start_offset);
    void reset_current_run() noexcept;
    void flush_current(std::size_t fallback_end, bool use_top_span);
    void finalize_active_link(std::size_t close_end);
    void pop_top(std::size_t close_end);
    void append_text(std::string_view seg, std::size_t seg_start, std::size_t seg_end);

    void handle_head_meta(const CherryTagAttrs& attrs);
    void handle_head_link(const CherryTagAttrs& attrs, std::size_t lt, std::size_t pos);
    void handle_iframe(const CherryTagAttrs& attrs, std::size_t lt, std::size_t& pos, bool self_closing);
    void handle_math_container(
        const std::string& tag_name,
        const CherryTagAttrs& attrs,
        std::size_t lt,
        std::size_t& pos,
        bool self_closing);
    void handle_img(const CherryTagAttrs& attrs, std::size_t lt, std::size_t pos);
    bool handle_figure(const CherryTagAttrs& attrs, std::size_t lt, std::size_t& pos);
    void handle_pre(const CherryTagAttrs& attrs, std::size_t lt, std::size_t& pos);
    bool handle_table(const CherryTagAttrs& attrs, std::size_t lt, std::size_t& pos);
    bool handle_demo_box(
        const std::string& tag_name,
        const CherryTagAttrs& attrs,
        std::size_t lt,
        std::size_t& pos,
        bool demo_by_class);
    void finalize_document();
};

}

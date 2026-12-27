#include "sentinel/html/html_markdown.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "html_cherry_internal.hpp"
#include "html_markdown_ast.hpp"
#include "html_scan_utils.hpp"
#include "sentinel/html/html_table_code.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

using detail::MdNode;
using RenderState = detail::MdRenderState;
using detail::render_inline_children;
using detail::render_inline_node;

void render_block_children(
    const MdNode& node,
    RenderState& st,
    std::vector<std::string>& blocks_out);

std::string render_figure_block(const MdNode& node, RenderState& st) {
    const bool prev_in_fig = st.in_figure_body;
    const std::string_view prev_fallback = st.figure_fallback_alt;
    const bool prev_captured = st.figure_captured_orig_alt;
    const std::string prev_first_alt = st.figure_first_orig_alt;
    const bool prev_saw_first = st.saw_first_block;
    const bool prev_media = st.saw_rendered_media;

    std::string all_caption_plain;
    for (const auto& ch : node.children) {
        if (!ch.is_text && ch.tag == "figcaption") {
            const std::string cp = detail::collect_plain_text(ch);
            if (!cp.empty()) {
                if (!all_caption_plain.empty()) all_caption_plain.push_back(' ');
                all_caption_plain.append(cp);
            }
        }
    }

    st.in_figure_body = true;
    st.figure_fallback_alt = all_caption_plain;
    st.figure_captured_orig_alt = false;
    st.figure_first_orig_alt.clear();

    std::vector<std::string> blocks;
    std::string trailing_caption_plain;
    std::string trailing_caption_md;
    MdNode pending_body;
    pending_body.attrs = node.attrs;

    auto flush_pending_body = [&]() {
        if (!pending_body.children.empty()) {
            render_block_children(pending_body, st, blocks);
            pending_body.children.clear();
        }
    };

    for (const auto& ch : node.children) {
        if (!ch.is_text && ch.tag == "figcaption") {
            flush_pending_body();
            st.in_figure_body = false;
            st.saw_rendered_media = false;
            const std::string cm = detail::trim_spaces_only(render_inline_children(ch, st));
            const bool cap_has_media = st.saw_rendered_media;
            st.in_figure_body = true;
            if (!cm.empty()) {
                if (cap_has_media) {
                    blocks.push_back(cm);
                } else {
                    const std::string cp = detail::collect_plain_text(ch);
                    if (!cp.empty()) {
                        if (!trailing_caption_plain.empty()) trailing_caption_plain.push_back(' ');
                        trailing_caption_plain.append(cp);
                    }
                    if (!trailing_caption_md.empty()) trailing_caption_md.push_back(' ');
                    trailing_caption_md.append(cm);
                }
            }
        } else {
            pending_body.children.push_back(ch);
        }
    }
    flush_pending_body();

    const bool captured_orig = st.figure_captured_orig_alt;
    const std::string first_orig_alt = st.figure_first_orig_alt;

    st.in_figure_body = prev_in_fig;
    st.figure_fallback_alt = prev_fallback;
    st.figure_captured_orig_alt = prev_captured;
    st.figure_first_orig_alt = prev_first_alt;
    st.saw_first_block = prev_saw_first;
    st.saw_rendered_media = prev_media;

    std::string out;
    for (std::size_t i = 0U; i < blocks.size(); ++i) {
        if (i > 0U) out.append("\n\n");
        out.append(blocks[i]);
    }
    if (out.empty()) return trailing_caption_md;
    if (!trailing_caption_md.empty() &&
        (!captured_orig || trailing_caption_md != trailing_caption_plain ||
         trailing_caption_plain != first_orig_alt)) {
        out.append("\n*");
        out.append(trailing_caption_md);
        out.push_back('*');
    }
    return out;
}

std::string render_table_block(
    const MdNode& table_node,
    std::string_view parent_cls,
    RenderState& st) {
    std::string code_fence;
    if (detail::try_render_code_gutter_table(table_node, st.raw_html, parent_cls, code_fence)) {
        return code_fence;
    }
    struct RowData {
        std::vector<std::string> cells{};
    };
    std::vector<RowData> head_rows;
    std::vector<RowData> body_rows;
    std::vector<RowData> foot_rows;

    auto parse_colspan = [](std::string_view raw) noexcept -> std::size_t {
        const std::string_view t = sentinel::trim_ascii(raw);
        if (t.empty()) return 1U;
        std::size_t v = 0U;
        for (const char ch : t) {
            if (ch < '0' || ch > '9') break;
            v = v * 10U + static_cast<std::size_t>(ch - '0');
            if (v >= 16U) return 16U;
        }
        return (v == 0U) ? 1U : v;
    };

    auto extract_row = [&](const MdNode& tr) -> RowData {
        RowData rd;
        for (const auto& cell : tr.children) {
            if (cell.is_text || (cell.tag != "th" && cell.tag != "td")) continue;
            const bool prev_cell = st.in_table_cell;
            st.in_table_cell = true;
            std::string rendered;
            bool has_block_child = false;
            for (const auto& cc : cell.children) {
                if (!cc.is_text && (cc.tag == "p" || cc.tag == "div")) {
                    has_block_child = true;
                    break;
                }
            }
            if (has_block_child) {
                for (const auto& cc : cell.children) {
                    const std::string part = detail::trim_spaces_only(render_inline_node(cc, st));
                    if (part.empty()) continue;
                    if (!rendered.empty()) rendered.append("<br>");
                    rendered.append(part);
                }
            } else {
                rendered = detail::trim_spaces_only(render_inline_children(cell, st));
            }
            st.in_table_cell = prev_cell;
            std::string single_line;
            single_line.reserve(rendered.size());
            for (const char ch : rendered) {
                single_line.push_back((ch == '\r' || ch == '\n') ? ' ' : ch);
            }
            rd.cells.push_back(detail::escape_gfm_table_pipes(detail::trim_spaces_only(single_line)));
            const std::size_t cspan = parse_colspan(cell.attr("colspan"));
            for (std::size_t k = 1U; k < cspan && rd.cells.size() < 32U; ++k) rd.cells.emplace_back();
        }
        return rd;
    };

    for (const auto& ch : table_node.children) {
        if (ch.is_text) continue;
        if (ch.tag == "thead" || ch.tag == "tbody" || ch.tag == "tfoot") {
            auto& dst = (ch.tag == "thead") ? head_rows : ((ch.tag == "tfoot") ? foot_rows : body_rows);
            for (const auto& r : ch.children) {
                if (!r.is_text && r.tag == "tr") {
                    RowData rd = extract_row(r);
                    if (!rd.cells.empty()) dst.push_back(std::move(rd));
                }
            }
        } else if (ch.tag == "tr") {
            RowData rd = extract_row(ch);
            if (!rd.cells.empty()) body_rows.push_back(std::move(rd));
        }
    }

    std::vector<RowData> all_rows;
    for (auto& r : head_rows) all_rows.push_back(std::move(r));
    for (auto& r : body_rows) all_rows.push_back(std::move(r));
    for (auto& r : foot_rows) all_rows.push_back(std::move(r));
    if (all_rows.empty()) return {};

    std::size_t num_cols = 0U;
    for (const auto& r : all_rows) num_cols = std::max(num_cols, r.cells.size());
    num_cols = std::min<std::size_t>(num_cols, 32U);
    if (num_cols == 0U) return {};

    std::string out;
    auto append_row = [&](const RowData& r) {
        out.push_back('|');
        for (std::size_t c = 0U; c < num_cols; ++c) {
            out.push_back(' ');
            if (c < r.cells.size()) out.append(r.cells[c]);
            out.append(" |");
        }
    };

    append_row(all_rows[0]);
    out.append("\n|");
    for (std::size_t c = 0U; c < num_cols; ++c) out.append(" --- |");
    for (std::size_t r = 1U; r < all_rows.size(); ++r) {
        out.push_back('\n');
        append_row(all_rows[r]);
    }
    return out;
}

std::string render_list_block(const MdNode& list_node, RenderState& st) {
    const bool ordered = (list_node.tag == "ol");
    std::uint32_t ordinal = 1U;
    if (ordered) {
        const std::string_view start_sv = sentinel::trim_ascii(list_node.attr("start"));
        if (!start_sv.empty()) {
            std::uint64_t val = 0ULL;
            bool any = false;
            for (const char ch : start_sv) {
                if (ch < '0' || ch > '9') break;
                any = true;
                val = val * 10ULL + static_cast<std::uint64_t>(ch - '0');
                if (val > 1000000ULL) {
                    val = 1000000ULL;
                    break;
                }
            }
            if (any) ordinal = static_cast<std::uint32_t>(val);
        }
    }

    std::vector<std::string> item_lines;
    for (const auto& li : list_node.children) {
        if (li.is_text || li.tag != "li") continue;
        const std::string marker = ordered ? (std::to_string(ordinal++) + ". ") : "- ";
        const std::string indent(marker.size(), ' ');

        std::vector<std::string> li_blocks;
        std::vector<bool> li_is_sublist;
        std::string inline_acc;

        auto flush_li_inline = [&]() {
            const std::string trimmed =
                detail::collapse_blank_lines_text(detail::trim_newlines_and_spaces(inline_acc));
            inline_acc.clear();
            if (!trimmed.empty()) {
                li_blocks.push_back(trimmed);
                li_is_sublist.push_back(false);
            }
        };

        for (std::size_t i = 0U; i < li.children.size(); ++i) {
            const auto& ch = li.children[i];
            if (!ch.is_text && ch.tag == "br") {
                const std::size_t last_br = detail::find_consecutive_br_run_end(li.children, i);
                if (last_br > i) {
                    flush_li_inline();
                    i = last_br;
                    continue;
                }
            }
            if (!ch.is_text && (ch.tag == "ul" || ch.tag == "ol")) {
                flush_li_inline();
                const std::string sub = render_list_block(ch, st);
                if (!sub.empty()) {
                    li_blocks.push_back(sub);
                    li_is_sublist.push_back(true);
                }
            } else if (!ch.is_text && detail::is_md_block_tag(ch.tag)) {
                flush_li_inline();
                std::vector<std::string> sub_blks;
                MdNode wrapper;
                wrapper.attrs = li.attrs;
                wrapper.children.push_back(ch);
                render_block_children(wrapper, st, sub_blks);
                for (auto& sb : sub_blks) {
                    li_blocks.push_back(std::move(sb));
                    li_is_sublist.push_back(false);
                }
            } else {
                const detail::InlineRenderResult part = detail::render_inline_node_split(ch, st);
                if (part.starts_with_break) flush_li_inline();
                for (std::size_t k = 0U; k < part.segments.size(); ++k) {
                    if (k > 0U) flush_li_inline();
                    const std::string& seg = part.segments[k];
                    if (!seg.empty()) {
                        if (!inline_acc.empty() && inline_acc.back() == ' ' && seg.front() == ' ') {
                            inline_acc.append(seg.substr(1U));
                        } else {
                            inline_acc.append(seg);
                        }
                    }
                }
                if (part.ends_with_break) flush_li_inline();
            }
        }
        flush_li_inline();
        if (li_blocks.empty()) continue;

        std::string item_str = marker + detail::indent_multiline_block(li_blocks[0], indent, false);
        for (std::size_t k = 1U; k < li_blocks.size(); ++k) {
            item_str.append(li_is_sublist[k] ? "\n" : "\n\n");
            item_str.append(detail::indent_multiline_block(li_blocks[k], indent, true));
        }
        item_lines.push_back(std::move(item_str));
    }

    std::string out;
    for (std::size_t i = 0U; i < item_lines.size(); ++i) {
        if (i > 0U) out.push_back('\n');
        out.append(item_lines[i]);
    }
    return out;
}

void render_block_children(
    const MdNode& node,
    RenderState& st,
    std::vector<std::string>& blocks_out) {
    std::string inline_acc;

    auto flush_inline = [&]() {
        const std::string trimmed =
            detail::collapse_blank_lines_text(detail::trim_newlines_and_spaces(inline_acc));
        inline_acc.clear();
        if (!trimmed.empty()) {
            blocks_out.push_back(trimmed);
            st.saw_first_block = true;
        }
    };

    for (std::size_t i = 0U; i < node.children.size(); ++i) {
        const auto& ch = node.children[i];
        if (ch.is_text) {
            const std::string part = detail::collapse_inline_ws(ch.text);
            if (!inline_acc.empty() && inline_acc.back() == ' ' && !part.empty() && part.front() == ' ') {
                inline_acc.append(part.substr(1U));
            } else {
                inline_acc.append(part);
            }
            continue;
        }

        const std::string& tag = ch.tag;
        if (tag == "br") {
            const std::size_t last_br = detail::find_consecutive_br_run_end(node.children, i);
            if (last_br > i) {
                flush_inline();
                i = last_br;
                continue;
            }
        }
        if (detail::ascii_iequals(ch.attr("data-sentinel-math"), "display")) {
            flush_inline();
            const std::string tex = detail::trim_newlines_and_spaces(detail::collect_raw_text(ch));
            if (!tex.empty()) {
                blocks_out.push_back("$$\n" + tex + "\n$$");
                st.saw_first_block = true;
            }
            continue;
        }

        if (tag.size() == 2U && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6') {
            flush_inline();
            const std::size_t level = static_cast<std::size_t>(tag[1] - '0');
            const bool prev_h = st.in_heading;
            const bool prev_media = st.saw_rendered_media;
            st.in_heading = true;
            st.saw_rendered_media = false;
            const std::string htext = detail::normalize_whitespace(render_inline_children(ch, st), false);
            const bool h_has_media = st.saw_rendered_media;
            st.in_heading = prev_h;
            st.saw_rendered_media = prev_media || h_has_media;
            if (!htext.empty()) {
                if (level == 1U && st.dedup_first_h1 && !st.saw_first_block) {
                    std::string visible_raw;
                    detail::append_heading_visible_raw(ch, st.base_url, visible_raw);
                    if (detail::normalize_heading_compare_text(visible_raw) == st.normalized_title) {
                        st.dedup_first_h1 = false;
                        if (h_has_media) {
                            st.replacement_front_title = "# " + htext;
                        }
                        continue;
                    }
                }
                blocks_out.push_back(std::string(level, '#') + " " + htext);
                st.saw_first_block = true;
            }
            continue;
        }

        if (tag == "hr") {
            flush_inline();
            blocks_out.emplace_back("---");
            st.saw_first_block = true;
            continue;
        }
        if (tag == "pre") {
            flush_inline();
            const std::string fenced = detail::render_pre_block_node(ch);
            if (!fenced.empty()) {
                blocks_out.push_back(fenced);
                st.saw_first_block = true;
            }
            continue;
        }
        if (tag == "figure") {
            flush_inline();
            const std::string fig = render_figure_block(ch, st);
            if (!fig.empty()) {
                blocks_out.push_back(fig);
                st.saw_first_block = true;
            }
            continue;
        }
        if (tag == "table") {
            flush_inline();
            const std::string tbl = render_table_block(ch, node.attr("class"), st);
            if (!tbl.empty()) {
                blocks_out.push_back(tbl);
                st.saw_first_block = true;
            }
            continue;
        }
        if (tag == "ul" || tag == "ol") {
            flush_inline();
            const std::string lst = render_list_block(ch, st);
            if (!lst.empty()) {
                blocks_out.push_back(lst);
                st.saw_first_block = true;
            }
            continue;
        }
        const bool is_callout_quote =
            detail::is_admonition_callout_candidate(tag, ch.attr("class"), ch.attr("id")) &&
            !detail::node_contains_layout_wrapper_tag(ch);
        if (tag == "blockquote" || is_callout_quote) {
            flush_inline();
            std::vector<std::string> qblocks;
            render_block_children(ch, st, qblocks);
            if (!qblocks.empty()) {
                std::string joined;
                for (std::size_t i = 0U; i < qblocks.size(); ++i) {
                    if (i > 0U) joined.append("\n\n");
                    joined.append(qblocks[i]);
                }
                blocks_out.push_back(detail::prefix_blockquote(joined));
                st.saw_first_block = true;
            }
            continue;
        }
        if (tag == "dl") {
            flush_inline();
            std::string dl_out;
            for (const auto& dc : ch.children) {
                if (dc.is_text) continue;
                if (dc.tag == "dt") {
                    const std::string term = detail::trim_spaces_only(render_inline_children(dc, st));
                    if (!term.empty()) {
                        if (!dl_out.empty()) dl_out.append("\n\n");
                        dl_out.append("**" + term + "**");
                    }
                } else if (dc.tag == "dd") {
                    std::vector<std::string> dd_blks;
                    render_block_children(dc, st, dd_blks);
                    if (!dd_blks.empty()) {
                        std::string joined;
                        for (std::size_t i = 0U; i < dd_blks.size(); ++i) {
                            if (i > 0U) joined.append("\n\n");
                            joined.append(dd_blks[i]);
                        }
                        if (!dl_out.empty()) dl_out.push_back('\n');
                        dl_out.append(": " + detail::indent_multiline_block(joined, "  ", false));
                    }
                }
            }
            if (!dl_out.empty()) {
                blocks_out.push_back(std::move(dl_out));
                st.saw_first_block = true;
            }
            continue;
        }
        if (tag == "details") {
            flush_inline();
            std::vector<std::string> det_blks;
            MdNode pending_body;
            pending_body.attrs = ch.attrs;
            auto flush_pending = [&]() {
                if (!pending_body.children.empty()) {
                    render_block_children(pending_body, st, det_blks);
                    pending_body.children.clear();
                }
            };
            for (const auto& dc : ch.children) {
                if (!dc.is_text && dc.tag == "summary") {
                    flush_pending();
                    const std::string sum = detail::trim_spaces_only(render_inline_children(dc, st));
                    if (!sum.empty()) det_blks.push_back("**" + sum + "**");
                } else {
                    pending_body.children.push_back(dc);
                }
            }
            flush_pending();
            for (auto& db : det_blks) {
                blocks_out.push_back(std::move(db));
                st.saw_first_block = true;
            }
            continue;
        }
        if (tag == "p" || tag == "div" || tag == "article" || tag == "section" ||
            tag == "main" || tag == "header" || tag == "footer" || tag == "aside" ||
            tag == "nav" || tag == "body" || tag == "html" || tag == "summary" ||
            tag == "dt" || tag == "dd") {
            flush_inline();
            render_block_children(ch, st, blocks_out);
            continue;
        }

        const bool wraps_blocks =
            tag != "code" && tag != "kbd" && tag != "samp" && detail::node_contains_block_child(ch);
        if (wraps_blocks) flush_inline();
        const detail::InlineRenderResult part = detail::render_inline_node_split(ch, st);
        if (part.starts_with_break) flush_inline();
        for (std::size_t k = 0U; k < part.segments.size(); ++k) {
            if (k > 0U) flush_inline();
            const std::string& seg = part.segments[k];
            if (!seg.empty()) {
                if (!inline_acc.empty() && inline_acc.back() == ' ' && seg.front() == ' ') {
                    inline_acc.append(seg.substr(1U));
                } else {
                    inline_acc.append(seg);
                }
            }
        }
        if (wraps_blocks || part.ends_with_break) flush_inline();
    }
    flush_inline();
}

}

std::string convert_clean_html_to_markdown(
    std::string_view clean_html,
    std::string_view base_url,
    const HtmlMarkdownOptions& options) {
    const MdNode root = detail::parse_html_to_ast(clean_html, base_url);

    std::vector<std::string> blocks;
    std::size_t front_title_idx = static_cast<std::size_t>(-1);
    if (options.include_front_header) {
        const std::string clean_title = detail::normalize_whitespace(options.title, false);
        if (!clean_title.empty()) {
            front_title_idx = blocks.size();
            blocks.push_back("# " + clean_title);
        }
        const std::string clean_author = detail::normalize_whitespace(options.author, false);
        const std::string clean_pub = detail::normalize_whitespace(options.published_at, false);
        if (!clean_author.empty() || !clean_pub.empty()) {
            std::string meta;
            if (!clean_author.empty()) meta.append("Author: " + clean_author);
            if (!clean_pub.empty()) {
                if (!meta.empty()) meta.append(" | ");
                meta.append("Published: " + clean_pub);
            }
            blocks.push_back(std::move(meta));
        }
    }

    RenderState st;
    st.raw_html = clean_html;
    st.base_url = base_url;
    st.normalized_title = detail::normalize_heading_compare_text(options.title);
    st.dedup_first_h1 = options.include_front_header && !st.normalized_title.empty();

    std::vector<std::string> body_blocks;
    render_block_children(root, st, body_blocks);
    if (!st.replacement_front_title.empty() && front_title_idx < blocks.size()) {
        blocks[front_title_idx] = std::move(st.replacement_front_title);
    }
    for (auto& b : body_blocks) blocks.push_back(std::move(b));

    if (blocks.empty()) return {};
    std::string out;
    for (std::size_t i = 0U; i < blocks.size(); ++i) {
        if (i > 0U) out.append("\n\n");
        out.append(blocks[i]);
    }
    out.push_back('\n');
    return out;
}

}

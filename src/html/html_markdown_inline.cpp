#include "html_markdown_ast.hpp"

#include <cctype>
#include <string>
#include <string_view>
#include <utility>

#include "html_cherry_internal.hpp"
#include "html_scan_utils.hpp"
#include "sentinel/html/html_table_code.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html::detail {

namespace {

bool is_display_math_segment(std::string_view seg) noexcept {
    return seg.size() >= 6U && seg.substr(0U, 3U) == "$$\n" &&
           seg.substr(seg.size() - 3U) == "\n$$";
}

bool has_non_ws(std::string_view sv) noexcept {
    for (const char ch : sv) {
        if (std::isspace(static_cast<unsigned char>(ch)) == 0) return true;
    }
    return false;
}

void trim_trailing_horiz_ws(std::string& s) noexcept {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
}

std::string_view strip_leading_break_ws(std::string_view sv, bool in_table_cell) noexcept {
    std::size_t lead = 0U;
    while (lead < sv.size() &&
           (sv[lead] == ' ' || sv[lead] == '\t' || (!in_table_cell && sv[lead] == '\n'))) {
        ++lead;
    }
    sv.remove_prefix(lead);
    return sv;
}

void append_text_to_cur(std::string& cur, std::string_view part) {
    if (part.empty()) return;
    if (!cur.empty() && cur.back() == ' ' && part.front() == ' ') {
        cur.append(part.substr(1U));
    } else {
        cur.append(part);
    }
}

template <typename WrapFn>
InlineRenderResult wrap_inline_result(
    const InlineRenderResult& inner,
    WrapFn&& wrap_segment,
    bool preserve_outer_ws,
    bool preserve_ws_only_as_space) {
    InlineRenderResult out;
    out.starts_with_break = inner.starts_with_break;
    out.ends_with_break = inner.ends_with_break;
    if (inner.segments.empty()) return out;

    if (inner.segments.size() == 1U && !inner.starts_with_break && !inner.ends_with_break) {
        const std::string_view sv = inner.segments[0];
        std::size_t lead = 0U;
        while (lead < sv.size() && std::isspace(static_cast<unsigned char>(sv[lead])) != 0) ++lead;
        if (lead == sv.size()) {
            if (preserve_ws_only_as_space && !sv.empty()) out.segments.emplace_back(" ");
            return out;
        }
        std::size_t trail = sv.size();
        while (trail > lead && std::isspace(static_cast<unsigned char>(sv[trail - 1U])) != 0) --trail;
        const std::string_view core = sv.substr(lead, trail - lead);
        std::string wrapped;
        if (preserve_outer_ws && lead > 0U) wrapped.push_back(' ');
        if (is_display_math_segment(core)) {
            wrapped.append(core);
        } else {
            wrapped.append(wrap_segment(core));
        }
        if (preserve_outer_ws && trail < sv.size()) wrapped.push_back(' ');
        out.segments.push_back(std::move(wrapped));
        return out;
    }

    for (std::size_t i = 0U; i < inner.segments.size(); ++i) {
        const std::string_view seg = inner.segments[i];
        std::size_t lead = 0U;
        while (lead < seg.size() && std::isspace(static_cast<unsigned char>(seg[lead])) != 0) ++lead;
        std::size_t trail = seg.size();
        while (trail > lead && std::isspace(static_cast<unsigned char>(seg[trail - 1U])) != 0) --trail;
        if (trail == lead) continue;
        const std::string_view core = seg.substr(lead, trail - lead);
        std::string wrapped;
        if (preserve_outer_ws && i == 0U && !inner.starts_with_break && lead > 0U &&
            (seg[0] == ' ' || seg[0] == '\t')) {
            wrapped.push_back(' ');
        }
        if (is_display_math_segment(core)) {
            wrapped.append(core);
        } else {
            wrapped.append(wrap_segment(core));
        }
        if (preserve_outer_ws && i + 1U == inner.segments.size() && !inner.ends_with_break &&
            trail < seg.size() && (seg.back() == ' ' || seg.back() == '\t')) {
            wrapped.push_back(' ');
        }
        out.segments.push_back(std::move(wrapped));
    }
    return out;
}

InlineRenderResult wrap_inline_delimiter_result(
    const InlineRenderResult& inner,
    std::string_view delim) {
    return wrap_inline_result(
        inner,
        [&](std::string_view core) {
            std::string s;
            s.reserve(core.size() + 2U * delim.size());
            s.append(delim);
            s.append(core);
            s.append(delim);
            return s;
        },
        true,
        true);
}

InlineRenderResult wrap_inline_link_result(
    const InlineRenderResult& inner,
    std::string_view esc_href) {
    return wrap_inline_result(
        inner,
        [&](std::string_view core) {
            std::string s;
            s.reserve(core.size() + esc_href.size() + 4U);
            s.push_back('[');
            s.append(core);
            s.append("](");
            s.append(esc_href);
            s.push_back(')');
            return s;
        },
        true,
        false);
}

InlineRenderResult single_inline_segment(std::string s) {
    InlineRenderResult res;
    if (!s.empty()) res.segments.push_back(std::move(s));
    return res;
}

std::string render_img_markdown(
    const MdNode& img_node,
    std::string_view picture_srcset,
    std::string_view fallback_alt,
    MdRenderState& st) {
    const std::string url = resolve_img_node_url(img_node, picture_srcset, st.base_url);
    if (url.empty()) return {};
    st.saw_rendered_media = true;
    const std::string_view raw_alt = img_node.attr("alt");
    if (st.in_figure_body && !st.figure_captured_orig_alt) {
        st.figure_first_orig_alt = normalize_whitespace(raw_alt, false);
        st.figure_captured_orig_alt = true;
    }
    const std::string_view eff_fallback =
        !fallback_alt.empty() ? fallback_alt : (st.in_figure_body ? st.figure_fallback_alt : std::string_view{});
    const std::string alt = escape_md_alt(!raw_alt.empty() ? raw_alt : eff_fallback);
    return "![" + alt + "](" + escape_md_url(url) + ")";
}

InlineRenderResult render_code_inline_split(const MdNode& node, MdRenderState& st) {
    InlineRenderResult res;
    std::string cur_seg;
    std::string text_buf;
    bool pending_break = false;
    bool pending_single_br = false;
    bool in_br_run = false;

    auto flush_text_buf = [&](bool before_media) {
        if (text_buf.empty()) return;
        const bool had_lead_ws = std::isspace(static_cast<unsigned char>(text_buf.front())) != 0;
        const bool had_trail_ws = std::isspace(static_cast<unsigned char>(text_buf.back())) != 0;
        const std::string code_text = normalize_whitespace(text_buf, false);
        text_buf.clear();
        if (code_text.empty()) {
            if (before_media && !cur_seg.empty() && cur_seg.back() != ' ') cur_seg.push_back(' ');
            return;
        }
        if (had_lead_ws && !cur_seg.empty() && cur_seg.back() != ' ') cur_seg.push_back(' ');
        cur_seg.append(format_inline_code_span(code_text));
        if (before_media && had_trail_ws) cur_seg.push_back(' ');
    };

    auto record_break = [&]() {
        flush_text_buf(false);
        if (has_non_ws(cur_seg)) {
            trim_trailing_horiz_ws(cur_seg);
            res.segments.push_back(std::move(cur_seg));
            cur_seg.clear();
            pending_break = true;
        } else if (!res.segments.empty()) {
            cur_seg.clear();
            pending_break = true;
        } else {
            cur_seg.clear();
            res.starts_with_break = true;
            pending_break = true;
        }
    };

    auto walk = [&](auto&& self, const MdNode& cur) -> void {
        for (const auto& ch : cur.children) {
            if (ch.is_text) {
                const bool non_ws = has_non_ws(ch.text);
                if (in_br_run) {
                    if (!non_ws) continue;
                    in_br_run = false;
                    pending_single_br = false;
                    pending_break = false;
                } else if (non_ws) {
                    pending_single_br = false;
                    pending_break = false;
                }
                text_buf.append(ch.text);
                continue;
            }
            if (ch.tag == "br") {
                if (in_br_run) continue;
                if (pending_single_br) {
                    pending_single_br = false;
                    in_br_run = true;
                    record_break();
                    continue;
                }
                pending_single_br = true;
                text_buf.push_back('\n');
                continue;
            }
            if (ch.tag == "img" || ch.tag == "picture") {
                const std::string media = render_inline_node(ch, st);
                if (!media.empty()) {
                    in_br_run = false;
                    pending_single_br = false;
                    pending_break = false;
                    flush_text_buf(true);
                    cur_seg.append(media);
                }
                continue;
            }
            if (ch.tag == "a" && node_contains_renderable_media(ch, st.base_url)) {
                const InlineRenderResult link_res = render_inline_node_split(ch, st);
                if (link_res.starts_with_break) {
                    in_br_run = true;
                    pending_single_br = false;
                    record_break();
                }
                for (std::size_t k = 0U; k < link_res.segments.size(); ++k) {
                    if (k > 0U) {
                        in_br_run = true;
                        pending_single_br = false;
                        record_break();
                    } else if (!link_res.starts_with_break) {
                        flush_text_buf(true);
                    }
                    if (has_non_ws(link_res.segments[k])) {
                        in_br_run = false;
                        pending_single_br = false;
                        pending_break = false;
                    }
                    cur_seg.append(link_res.segments[k]);
                }
                if (link_res.ends_with_break) {
                    in_br_run = true;
                    pending_single_br = false;
                    record_break();
                }
                continue;
            }
            self(self, ch);
        }
    };

    walk(walk, node);
    flush_text_buf(false);
    if (has_non_ws(cur_seg)) {
        trim_trailing_horiz_ws(cur_seg);
        res.segments.push_back(std::move(cur_seg));
    }
    if (pending_break) res.ends_with_break = true;
    return res;
}

}

std::string join_inline_result(const InlineRenderResult& res, bool in_table_cell) {
    if (res.segments.empty()) return {};
    std::string out = res.segments[0];
    const std::string_view sep = in_table_cell ? "<br>" : "\n\n";
    for (std::size_t i = 1U; i < res.segments.size(); ++i) {
        out.append(sep);
        out.append(res.segments[i]);
    }
    return out;
}

InlineRenderResult render_inline_node_split(const MdNode& node, MdRenderState& st) {
    if (node.is_text) {
        const std::string collapsed = collapse_inline_ws(node.text);
        return single_inline_segment(st.in_link ? escape_md_link_text(collapsed) : collapsed);
    }
    const std::string& tag = node.tag;
    if (tag == "br") return single_inline_segment(st.in_table_cell ? "<br>" : "  \n");
    if (tag == "img") return single_inline_segment(render_img_markdown(node, {}, {}, st));
    if (tag == "picture") {
        const std::string psrc = find_picture_srcset(node);
        const MdNode* im = find_first_img_child(node);
        return single_inline_segment(
            (im != nullptr) ? render_img_markdown(*im, psrc, {}, st) : std::string{});
    }
    const std::string_view math_mode = node.attr("data-sentinel-math");
    if (!math_mode.empty()) {
        const std::string tex = trim_newlines_and_spaces(collect_raw_text(node));
        if (tex.empty()) return {};
        if (ascii_iequals(math_mode, "display")) {
            if (st.in_table_cell) return single_inline_segment("$$" + tex + "$$");
            return InlineRenderResult{true, true, {"$$\n" + tex + "\n$$"}};
        }
        return single_inline_segment("$" + tex + "$");
    }
    if (tag == "code" || tag == "kbd" || tag == "samp") {
        return render_code_inline_split(node, st);
    }
    if (tag == "strong" || tag == "b") {
        if (st.in_strong) return render_inline_children_split(node, st);
        st.in_strong = true;
        const InlineRenderResult inner = render_inline_children_split(node, st);
        st.in_strong = false;
        return wrap_inline_delimiter_result(inner, "**");
    }
    if (tag == "em" || tag == "i") {
        if (st.in_em) return render_inline_children_split(node, st);
        st.in_em = true;
        const InlineRenderResult inner = render_inline_children_split(node, st);
        st.in_em = false;
        return wrap_inline_delimiter_result(inner, "*");
    }
    if (tag == "del" || tag == "s" || tag == "strike") {
        if (st.in_del) return render_inline_children_split(node, st);
        st.in_del = true;
        const InlineRenderResult inner = render_inline_children_split(node, st);
        st.in_del = false;
        return wrap_inline_delimiter_result(inner, "~~");
    }
    if (tag == "sup" || tag == "sub") {
        const InlineRenderResult inner = render_inline_children_split(node, st);
        return wrap_inline_result(
            inner,
            [&](std::string_view core) { return "<" + tag + ">" + std::string(core) + "</" + tag + ">"; },
            false,
            false);
    }
    if (tag == "a") {
        const std::string_view raw_href = node.attr("href");
        if (st.in_heading) {
            const std::string plain = collect_plain_text(node);
            const std::string_view tr_href = sentinel::trim_ascii(raw_href);
            if ((tr_href.empty() || tr_href.front() == '#') &&
                is_permalink_only_text(plain) &&
                !node_contains_renderable_media(node, st.base_url)) {
                return {};
            }
        }
        const std::string safe_href = sanitize_html_url(raw_href, st.base_url, true);
        if (safe_href.empty()) return render_inline_children_split(node, st);
        const bool prev_in_link = st.in_link;
        st.in_link = true;
        const InlineRenderResult inner = render_inline_children_split(node, st);
        st.in_link = prev_in_link;
        const std::string esc_href = escape_md_url(safe_href);
        if (node_is_pure_image_or_picture(node)) {
            const std::string trimmed_img = trim_spaces_only(join_inline_result(inner, st.in_table_cell));
            return trimmed_img.empty()
                ? InlineRenderResult{}
                : single_inline_segment("[" + trimmed_img + "](" + esc_href + ")");
        }
        return wrap_inline_link_result(inner, esc_href);
    }
    return render_inline_children_split(node, st);
}

InlineRenderResult render_inline_children_split(const MdNode& node, MdRenderState& st) {
    InlineRenderResult res;
    std::string cur;
    bool pending_break = false;

    auto record_break = [&]() {
        if (has_non_ws(cur)) {
            trim_trailing_horiz_ws(cur);
            res.segments.push_back(std::move(cur));
            cur.clear();
            pending_break = true;
        } else if (!res.segments.empty()) {
            cur.clear();
            pending_break = true;
        } else {
            cur.clear();
            res.starts_with_break = true;
            pending_break = true;
        }
    };

    auto append_segment_text = [&](std::string_view part) {
        if (part.empty()) return;
        if (pending_break) {
            if (!has_non_ws(part)) return;
            part = strip_leading_break_ws(part, st.in_table_cell);
            if (part.empty()) return;
            pending_break = false;
        }
        append_text_to_cur(cur, part);
    };

    auto append_child_result = [&](const InlineRenderResult& child) {
        if (st.in_heading) {
            for (std::size_t k = 0U; k < child.segments.size(); ++k) {
                if (k > 0U && !cur.empty() && cur.back() != ' ') cur.push_back(' ');
                append_text_to_cur(cur, child.segments[k]);
            }
            return;
        }
        if (child.starts_with_break) record_break();
        for (std::size_t k = 0U; k < child.segments.size(); ++k) {
            if (k > 0U) record_break();
            append_segment_text(child.segments[k]);
        }
        if (child.ends_with_break) record_break();
    };

    for (std::size_t i = 0U; i < node.children.size(); ++i) {
        const auto& ch = node.children[i];
        if (!ch.is_text && ch.tag == "br") {
            const std::size_t last_br = find_consecutive_br_run_end(node.children, i);
            if (last_br > i) {
                i = last_br;
                if (st.in_heading) {
                    if (!cur.empty() && cur.back() != ' ') cur.push_back(' ');
                } else {
                    record_break();
                }
                continue;
            }
            if (pending_break && st.in_table_cell) continue;
            append_segment_text(st.in_table_cell ? "<br>" : "  \n");
            continue;
        }
        if (!ch.is_text && is_md_block_tag(ch.tag)) {
            const InlineRenderResult part = render_inline_node_split(ch, st);
            bool any_non_ws = false;
            for (const auto& s : part.segments) {
                if (has_non_ws(s)) {
                    any_non_ws = true;
                    break;
                }
            }
            if (!any_non_ws) continue;
            if (st.in_heading) {
                if (!cur.empty() && cur.back() != ' ') cur.push_back(' ');
                append_child_result(part);
                if (!cur.empty() && cur.back() != ' ') cur.push_back(' ');
            } else {
                record_break();
                for (std::size_t k = 0U; k < part.segments.size(); ++k) {
                    if (k > 0U) record_break();
                    const std::string trimmed = st.in_table_cell
                        ? trim_spaces_only(part.segments[k])
                        : trim_newlines_and_spaces(part.segments[k]);
                    append_segment_text(trimmed);
                }
                record_break();
            }
            continue;
        }
        append_child_result(render_inline_node_split(ch, st));
    }

    if (!cur.empty()) {
        if (has_non_ws(cur) || (res.segments.empty() && !res.starts_with_break && !pending_break)) {
            res.segments.push_back(std::move(cur));
        }
    }
    if (pending_break) res.ends_with_break = true;
    return res;
}

std::string render_inline_node(const MdNode& node, MdRenderState& st) {
    return join_inline_result(render_inline_node_split(node, st), st.in_table_cell);
}

std::string render_inline_children(const MdNode& node, MdRenderState& st) {
    return join_inline_result(render_inline_children_split(node, st), st.in_table_cell);
}

}

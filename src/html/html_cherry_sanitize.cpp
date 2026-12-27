#include "html_cherry_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "html_scan_utils.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html::detail {

namespace {

bool is_cell_block_boundary_tag(std::string_view tag) noexcept {
    static constexpr std::array<std::string_view, 15> kCellBlocks{
        "p", "div", "li", "h1", "h2", "h3", "h4", "h5", "h6",
        "blockquote", "dt", "dd", "tr", "ul", "ol",
    };
    for (const auto b : kCellBlocks) {
        if (tag == b) return true;
    }
    return false;
}

bool is_demo_preserved_block_tag(std::string_view tag) noexcept {
    static constexpr std::array<std::string_view, 10> kDemoBlocks{
        "p", "div", "blockquote", "ul", "ol", "li", "h4", "h5", "h6", "section",
    };
    for (const auto b : kDemoBlocks) {
        if (tag == b) return true;
    }
    return false;
}

std::string canonical_inline_tag(std::string_view lower_tag) {
    if (lower_tag == "strong" || lower_tag == "b") return "strong";
    if (lower_tag == "em" || lower_tag == "i") return "em";
    if (lower_tag == "del" || lower_tag == "s" || lower_tag == "strike") return "del";
    if (lower_tag == "code" || lower_tag == "kbd" || lower_tag == "samp" ||
        lower_tag == "sup" || lower_tag == "sub") {
        return std::string(lower_tag);
    }
    return {};
}

template <bool SkipHidden = false, typename TagPred>
bool fragment_has_open_tag_matching(
    std::string_view frag,
    TagPred&& pred,
    bool in_article_or_main = false) noexcept(!SkipHidden) {
    std::size_t pos = 0U;
    while (pos < frag.size()) {
        const std::size_t lt = frag.find('<', pos);
        if (lt == std::string_view::npos || lt + 1U >= frag.size()) break;
        if (frag.substr(lt, 4U) == "<!--") {
            const std::size_t ec = frag.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? frag.size() : (ec + 3U);
            continue;
        }
        const std::size_t gt = find_tag_end(frag, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw = frag.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw.empty() || std::isalpha(static_cast<unsigned char>(raw[0])) == 0) continue;
        std::size_t ne = 0U;
        while (ne < raw.size() && std::isspace(static_cast<unsigned char>(raw[ne])) == 0 && raw[ne] != '/') ++ne;
        const std::string_view tname = raw.substr(0U, ne);
        if (ascii_iequals(tname, "script") || ascii_iequals(tname, "style")) {
            const std::size_t cp = find_closing_raw_tag(frag, pos, tname);
            const std::size_t cgt = (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
            continue;
        }
        if constexpr (SkipHidden) {
            if (try_skip_hidden_or_dropped_tag(frag, raw, in_article_or_main, pos)) continue;
        }
        if (pred(tname)) return true;
    }
    return false;
}

bool fragment_has_open_tag_in(
    std::string_view frag,
    std::span<const std::string_view> tags) noexcept {
    return fragment_has_open_tag_matching(frag, [&](std::string_view tname) noexcept {
        for (const auto target : tags) {
            if (ascii_iequals(tname, target)) return true;
        }
        return false;
    });
}

}

bool fragment_contains_media_tag(std::string_view frag) noexcept {
    return contains_ci(frag, "<img") || contains_ci(frag, "<picture");
}

bool fragment_contains_major_layout_tag(std::string_view frag) noexcept {
    static constexpr std::array<std::string_view, 12> kMajorTags{
        "article", "main", "nav", "aside", "header", "footer",
        "h1", "h2", "h3", "pre", "table", "form",
    };
    return fragment_has_open_tag_in(frag, kMajorTags);
}

bool fragment_contains_layout_wrapper_tag(std::string_view frag, bool in_article_or_main) {
    return fragment_has_open_tag_matching<true>(frag, is_layout_wrapper_tag, in_article_or_main);
}

bool fragment_contains_figure_block_tag(std::string_view frag) noexcept {
    static constexpr std::array<std::string_view, 15> kFigBlockTags{
        "pre", "table", "blockquote", "ul", "ol", "dl", "details", "hr",
        "h1", "h2", "h3", "h4", "h5", "h6", "figure",
    };
    return fragment_has_open_tag_in(frag, kFigBlockTags);
}

std::string strip_html_tags_to_text(std::string_view frag) {
    std::string out;
    out.reserve(frag.size());
    std::size_t pos = 0U;
    while (pos < frag.size()) {
        const std::size_t lt = frag.find('<', pos);
        const std::size_t end = (lt == std::string_view::npos) ? frag.size() : lt;
        if (end > pos) out.append(decode_html_entities(frag.substr(pos, end - pos)));
        if (lt == std::string_view::npos) break;
        if (frag.substr(lt, 4U) == "<!--") {
            const std::size_t ec = frag.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? frag.size() : (ec + 3U);
            continue;
        }
        const std::size_t gt = find_tag_end(frag, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view inner = frag.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (!inner.empty() && inner[0] != '/' && inner[0] != '!' && inner[0] != '?') {
            const SubTagInfo st = parse_sub_start_tag(inner);
            const std::string t = sentinel::to_lower_ascii(st.raw_name);
            if (t == "script" || t == "style") {
                const std::size_t cp = find_closing_raw_tag(frag, pos, t);
                const std::size_t cgt =
                    (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
                pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
            } else if (!st.self_closing && t == "annotation") {
                pos = skip_nested_element(frag, pos, t);
            } else if (t == "br") {
                out.push_back(' ');
            }
        }
    }
    return normalize_whitespace(out, false);
}

SanitizedFragmentResult sanitize_html_fragment(
    std::string_view frag,
    std::size_t frag_base_offset,
    const FragmentContext& ctx) {
    SanitizedFragmentResult res;
    res.clean_html.reserve(frag.size() + 32U);
    res.plain_text.reserve(frag.size());

    struct OpenTag {
        std::string src_tag{};
        std::string emitted_tag{};
        bool is_link{false};
        bool is_picture{false};
        std::size_t link_open_lt{0U};
        std::string link_href{};
        std::string link_rel{};
        std::string link_cls{};
        std::string link_id{};
        std::string link_label{};
        std::string link_text{};
    };

    std::vector<OpenTag> stack;
    stack.reserve(16U);
    int link_depth = 0;
    int picture_depth = 0;
    std::string pending_pic_srcset{};
    bool saw_content = false;
    bool pending_cell_br = false;

    auto flush_pending_cell_br = [&]() {
        if (ctx.cell_block_br && pending_cell_br) {
            res.clean_html.append("<br>");
            if (!res.plain_text.empty() && res.plain_text.back() != ' ' &&
                res.plain_text.back() != '\n') {
                res.plain_text.push_back(' ');
            }
            pending_cell_br = false;
        }
    };

    auto ensure_plain_block_sep = [&]() {
        if (!res.plain_text.empty() && res.plain_text.back() != '\n') {
            res.plain_text.append("\n\n");
        } else if (!res.plain_text.empty() && res.plain_text.back() == '\n' &&
                   (res.plain_text.size() < 2U || res.plain_text[res.plain_text.size() - 2U] != '\n')) {
            res.plain_text.push_back('\n');
        }
    };

    auto append_text = [&](std::string_view raw_seg) {
        if (raw_seg.empty()) return;
        const std::string decoded = decode_html_entities(raw_seg);
        const bool has_non_ws = !sentinel::trim_ascii(decoded).empty();
        if (ctx.cell_block_br && pending_cell_br && !has_non_ws) return;
        if (has_non_ws) {
            flush_pending_cell_br();
            saw_content = true;
        }
        res.clean_html.append(escape_html_text(decoded));
        res.plain_text.append(decoded);
        if (link_depth > 0) {
            for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                if (it->is_link) {
                    it->link_text.append(decoded);
                    break;
                }
            }
        }
    };

    auto pop_open_tag = [&](std::size_t close_offset) {
        if (stack.empty()) return;
        OpenTag top = std::move(stack.back());
        stack.pop_back();
        if (!top.emitted_tag.empty()) {
            res.clean_html.append("</");
            res.clean_html.append(top.emitted_tag);
            res.clean_html.push_back('>');
        }
        if (top.is_picture && picture_depth > 0) {
            --picture_depth;
            if (picture_depth == 0) pending_pic_srcset.clear();
        }
        if (top.is_link) {
            if (link_depth > 0) --link_depth;
            const std::string ltext = normalize_whitespace(top.link_text, false);
            res.link_char_count += count_non_ws_codepoints(ltext);
            if (!top.link_href.empty()) {
                HtmlLink lnk;
                lnk.resolved_url = top.link_href;
                lnk.text = !ltext.empty() ? ltext : top.link_label;
                lnk.rel = top.link_rel;
                lnk.raw_byte_offset = top.link_open_lt;
                lnk.raw_byte_end = close_offset;
                lnk.dom_depth = static_cast<std::uint16_t>(
                    std::min<std::size_t>(ctx.base_depth + stack.size() + 1U, 65535U));
                lnk.parent_node_id = ctx.parent_node_id;
                lnk.anchor_block_index = ctx.anchor_item_index;
                lnk.dom_path = ctx.dom_path_prefix.empty() ? "a" : (ctx.dom_path_prefix + " > a");
                lnk.class_tokens = tokenize_class_and_id(top.link_cls, top.link_id);
                lnk.in_nav_or_aside = ctx.in_nav_aside;
                classify_link_navigation_cues(
                    lnk.text, lnk.rel, lnk.is_prev_cue, lnk.is_next_cue, lnk.is_toc_cue, lnk.resolved_url);
                lnk.has_ad_hint = has_image_or_link_ad_hint(
                    top.link_cls, top.link_id, lnk.rel, lnk.resolved_url, lnk.text);
                res.links.push_back(std::move(lnk));
            }
        }
    };

    std::size_t pos = 0U;
    while (pos < frag.size()) {
        const std::size_t lt = frag.find('<', pos);
        const std::size_t end = (lt == std::string_view::npos) ? frag.size() : lt;
        if (end > pos) append_text(frag.substr(pos, end - pos));
        if (lt == std::string_view::npos) break;
        if (lt + 1U >= frag.size()) {
            append_text("<");
            break;
        }
        if (frag.substr(lt, 4U) == "<!--") {
            const std::size_t ec = frag.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? frag.size() : (ec + 3U);
            continue;
        }
        if (lt + 9U <= frag.size() && ascii_iequals(frag.substr(lt, 9U), "<![cdata[")) {
            const std::size_t ec = frag.find("]]>", lt + 9U);
            pos = (ec == std::string_view::npos) ? frag.size() : (ec + 3U);
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(frag[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            append_text("<");
            pos = lt + 1U;
            continue;
        }
        if (nxt == '!' || nxt == '?') {
            const std::size_t gt = frag.find('>', lt + 2U);
            pos = (gt == std::string_view::npos) ? frag.size() : (gt + 1U);
            continue;
        }
        const std::size_t gt = find_tag_end(frag, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw_inner = frag.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty()) continue;

        if (raw_inner[0] == '/') {
            const std::string_view ci = sentinel::trim_ascii(raw_inner.substr(1U));
            std::size_t ne = 0U;
            while (ne < ci.size() && std::isspace(static_cast<unsigned char>(ci[ne])) == 0 && ci[ne] != '/') ++ne;
            const std::string close_tag = sentinel::to_lower_ascii(ci.substr(0U, ne));
            if (ctx.cell_block_br && saw_content && is_cell_block_boundary_tag(close_tag)) {
                pending_cell_br = true;
            }
            for (std::size_t idx = stack.size(); idx > 0U; --idx) {
                if (stack[idx - 1U].src_tag == close_tag) {
                    while (stack.size() >= idx) pop_open_tag(frag_base_offset + pos);
                    break;
                }
            }
            if (ctx.allow_block_p && is_demo_preserved_block_tag(close_tag) &&
                !res.plain_text.empty() && res.plain_text.back() != '\n') {
                res.plain_text.push_back('\n');
            }
            continue;
        }

        CherryTagAttrs attrs;
        const CherryStartTag st = parse_cherry_start_tag(raw_inner, &attrs);
        const std::string tag = sentinel::to_lower_ascii(st.raw_name);
        if (tag.empty()) continue;
        const bool self_closing =
            is_void_tag(tag) || (st.self_closing && !is_non_self_closing_html_tag(tag));

        if (tag == "script" || tag == "style") {
            const std::size_t cp = find_closing_raw_tag(frag, pos, tag);
            if (tag == "script" && contains_ci(attrs.base.type, "math/tex")) {
                const bool is_disp = contains_ci(attrs.base.type, "display");
                const std::string tex = normalize_whitespace(frag.substr(pos, cp - pos), true);
                if (!tex.empty()) {
                    flush_pending_cell_br();
                    saw_content = true;
                    res.has_math = true;
                    res.clean_html.append(
                        is_disp ? "<span data-sentinel-math=\"display\">"
                                : "<span data-sentinel-math=\"inline\">");
                    res.clean_html.append(escape_html_text(tex));
                    res.clean_html.append("</span>");
                    res.plain_text.append(tex);
                }
            }
            const std::size_t cgt = (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
            continue;
        }
        if (is_cherry_dropped_subtree_tag(tag)) {
            if (!self_closing) pos = skip_nested_element(frag, pos, tag);
            continue;
        }
        if (tag == "iframe") {
            const std::size_t close_end = self_closing ? pos : skip_nested_element(frag, pos, "iframe");
            if (ctx.allow_demo_iframe &&
                !is_element_hidden(tag, attrs, ctx.in_article || ctx.in_main, false)) {
                const std::string safe_src =
                    sanitize_html_url(attrs.base.src, ctx.effective_base_url, false);
                if (!safe_src.empty() && is_allowed_demo_iframe_url(safe_src)) {
                    const std::string cap = normalize_whitespace(
                        decode_html_entities(
                            !attrs.base.title_attr.empty() ? attrs.base.title_attr : attrs.base.aria_label),
                        false);
                    const std::string& label = cap.empty() ? safe_src : cap;
                    bool inside_p = false;
                    for (const auto& ot : stack) {
                        if (ot.emitted_tag == "p") {
                            inside_p = true;
                            break;
                        }
                    }
                    if (!inside_p) res.clean_html.append("<p>");
                    res.clean_html.append("<a href=\"");
                    res.clean_html.append(escape_html_attr(safe_src));
                    res.clean_html.append("\">");
                    res.clean_html.append(escape_html_text(label));
                    res.clean_html.append("</a>");
                    if (!inside_p) res.clean_html.append("</p>");
                    ensure_plain_block_sep();
                    res.plain_text.append(label);
                    res.plain_text.push_back('\n');
                    res.link_char_count += count_non_ws_codepoints(label);
                    saw_content = true;
                }
            }
            pos = close_end;
            continue;
        }

        if (is_math_container_tag(tag, attrs.base.cls)) {
            const std::size_t close_end = self_closing ? pos : skip_nested_element(frag, pos, tag);
            if (is_math_element_hidden(attrs)) {
                pos = close_end;
                continue;
            }
            const std::size_t inner_end = find_inner_end_before_close(frag, pos, close_end);
            bool is_disp = is_display_math_container(tag, attrs.base.cls, attrs.display);
            const std::string tex = extract_math_tex(
                frag.substr(pos, inner_end - pos),
                attrs.alttext, attrs.data_latex, attrs.data_tex, attrs.display, is_disp);
            if (!tex.empty()) {
                flush_pending_cell_br();
                saw_content = true;
                res.has_math = true;
                res.clean_html.append(
                    is_disp ? "<span data-sentinel-math=\"display\">"
                            : "<span data-sentinel-math=\"inline\">");
                res.clean_html.append(escape_html_text(tex));
                res.clean_html.append("</span>");
                res.plain_text.append(tex);
            }
            pos = close_end;
            continue;
        }

        if (is_element_hidden(tag, attrs, ctx.in_article || ctx.in_main,
                              tag == "img" || tag == "picture" || tag == "figure")) {
            if (!self_closing) {
                const std::size_t close_end = skip_nested_element(frag, pos, tag);
                if (!(!is_inline_style_hidden(attrs.style, true) &&
                      is_inline_style_hidden(attrs.style, false) &&
                      fragment_contains_media_tag(frag.substr(pos, close_end - pos)))) {
                    pos = close_end;
                    continue;
                }
            } else {
                continue;
            }
        }

        if (tag == "br") {
            pending_cell_br = false;
            saw_content = true;
            res.clean_html.append("<br>");
            res.plain_text.push_back('\n');
            continue;
        }
        if (tag == "picture" && !self_closing) {
            ++picture_depth;
            pending_pic_srcset.clear();
            stack.push_back(OpenTag{tag, {}, false, true, 0U, {}, {}, {}, {}, {}, {}});
            continue;
        }
        if (tag == "source" && picture_depth > 0 && pending_pic_srcset.empty()) {
            const std::string_view cand =
                !attrs.base.data_srcset.empty() ? attrs.base.data_srcset : attrs.base.srcset;
            if (!cand.empty()) pending_pic_srcset = std::string(cand);
            continue;
        }
        if (tag == "img") {
            RawImgAttrs rimg{
                attrs.base.src, attrs.base.srcset, attrs.base.data_original,
                attrs.base.data_lazy_src, attrs.base.data_src, attrs.base.data_actualsrc,
                attrs.base.data_echo, attrs.base.data_url, attrs.base.data_lazyload,
                attrs.base.data_srcset, pending_pic_srcset,
                attrs.base.alt, attrs.base.width, attrs.base.height, attrs.base.cls, attrs.base.id};
            const auto icls = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
            HtmlImage img = build_html_image(
                rimg, ctx.effective_base_url, frag_base_offset + lt, frag_base_offset + pos,
                static_cast<std::uint16_t>(std::min<std::size_t>(ctx.base_depth + stack.size() + 1U, 65535U)),
                ctx.dom_path_prefix.empty() ? "img" : (ctx.dom_path_prefix + " > img"),
                ctx.in_article, ctx.in_main, ctx.in_nav_aside, ctx.in_header_footer);
            img.parent_node_id = ctx.parent_node_id;
            img.anchor_block_index = ctx.anchor_item_index;
            img.class_tokens = icls;
            img.is_data_uri = contains_ci(attrs.base.src, "data:");
            img.resolved_url = sanitize_html_url(img.resolved_url, ctx.effective_base_url, false);
            if (is_valid_content_image(img, attrs.base.cls, attrs.base.id)) {
                flush_pending_cell_br();
                saw_content = true;
                res.clean_html.append("<img src=\"");
                res.clean_html.append(escape_html_attr(img.resolved_url));
                res.clean_html.append("\" alt=\"");
                res.clean_html.append(escape_html_attr(img.alt));
                res.clean_html.append("\">");
                res.images.push_back(std::move(img));
            }
            continue;
        }

        if (tag == "a" && !self_closing) {
            if (ctx.in_heading) {
                const std::size_t close_end = skip_nested_element(frag, pos, "a");
                const std::size_t inner_end = find_inner_end_before_close(frag, pos, close_end);
                const std::string_view inner_a = frag.substr(pos, inner_end - pos);
                const std::string stripped = strip_html_tags_to_text(inner_a);
                const std::string_view raw_href = sentinel::trim_ascii(attrs.base.href);
                if ((raw_href.empty() || raw_href.front() == '#') &&
                    is_permalink_only_text(stripped) && !fragment_contains_media_tag(inner_a)) {
                    pos = close_end;
                    continue;
                }
            }
            const std::string safe_href = sanitize_html_url(attrs.base.href, ctx.effective_base_url, true);
            OpenTag ot;
            ot.src_tag = tag;
            ot.is_link = true;
            ot.link_open_lt = frag_base_offset + lt;
            ot.link_href = safe_href;
            ot.link_rel = std::string(attrs.base.rel);
            ot.link_cls = std::string(attrs.base.cls);
            ot.link_id = std::string(attrs.base.id);
            ot.link_label = !attrs.base.aria_label.empty()
                ? std::string(attrs.base.aria_label)
                : std::string(attrs.base.title_attr);
            if (!safe_href.empty()) {
                flush_pending_cell_br();
                ot.emitted_tag = "a";
                res.clean_html.append("<a href=\"");
                res.clean_html.append(escape_html_attr(safe_href));
                res.clean_html.append("\">");
            }
            ++link_depth;
            stack.push_back(std::move(ot));
            continue;
        }

        if (ctx.cell_block_br && is_cell_block_boundary_tag(tag)) {
            if (saw_content) pending_cell_br = true;
            continue;
        }

        if (!self_closing) {
            if (ctx.allow_block_p && is_demo_preserved_block_tag(tag)) {
                const std::string emit_tag = (tag == "section") ? "div" : tag;
                res.clean_html.push_back('<');
                res.clean_html.append(emit_tag);
                res.clean_html.push_back('>');
                ensure_plain_block_sep();
                stack.push_back(OpenTag{tag, emit_tag, false, false, 0U, {}, {}, {}, {}, {}, {}});
                continue;
            }
            const std::string canon = canonical_inline_tag(tag);
            if (!canon.empty()) {
                flush_pending_cell_br();
                res.clean_html.push_back('<');
                res.clean_html.append(canon);
                res.clean_html.push_back('>');
                stack.push_back(OpenTag{tag, canon, false, false, 0U, {}, {}, {}, {}, {}, {}});
                continue;
            }
            if (tag == "span" && !attrs.data_sentinel_math.empty()) {
                flush_pending_cell_br();
                saw_content = true;
                const bool is_disp = ascii_iequals(attrs.data_sentinel_math, "display");
                res.has_math = true;
                res.clean_html.append(
                    is_disp ? "<span data-sentinel-math=\"display\">"
                            : "<span data-sentinel-math=\"inline\">");
                stack.push_back(OpenTag{tag, "span", false, false, 0U, {}, {}, {}, {}, {}, {}});
                continue;
            }
        }
    }

    while (!stack.empty()) pop_open_tag(frag_base_offset + frag.size());
    res.plain_text = normalize_whitespace(res.plain_text, ctx.allow_block_p);
    return res;
}

SanitizedFragmentResult sanitize_data_table_fragment(
    std::string_view table_inner,
    std::size_t table_base_offset,
    const FragmentContext& ctx) {
    SanitizedFragmentResult res;
    struct CleanCell {
        bool is_th{false};
        std::size_t colspan{1U};
        std::size_t rowspan{1U};
        std::string html{};
        std::string text{};
    };
    struct CleanRow {
        bool in_thead{false};
        std::vector<CleanCell> cells{};
    };

    std::vector<CleanRow> rows;
    bool in_thead = false;
    bool in_row = false;
    CleanRow cur_row;

    auto flush_row = [&]() {
        if (in_row && !cur_row.cells.empty()) rows.push_back(std::move(cur_row));
        cur_row = CleanRow{};
        in_row = false;
    };

    auto parse_span_num = [](std::string_view raw) noexcept -> std::size_t {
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

    auto find_table_boundary = [&](std::size_t start_pos, std::string_view own_tag, bool is_section, bool is_row)
        -> std::pair<std::size_t, std::size_t> {
        std::size_t content_end = table_inner.size();
        std::size_t next_pos = table_inner.size();
        std::size_t scan = start_pos;
        int nested_table_depth = 0;
        while (scan < table_inner.size()) {
            const std::size_t clt = table_inner.find('<', scan);
            if (clt == std::string_view::npos || clt + 1U >= table_inner.size()) break;
            if (table_inner.substr(clt, 4U) == "<!--") {
                const std::size_t ec = table_inner.find("-->", clt + 4U);
                scan = (ec == std::string_view::npos) ? table_inner.size() : (ec + 3U);
                continue;
            }
            const std::size_t cgt = find_tag_end(table_inner, clt + 1U);
            if (cgt == std::string_view::npos) break;
            const std::string_view cinner = table_inner.substr(clt + 1U, cgt - clt - 1U);
            if (!cinner.empty() && cinner[0] == '/') {
                const std::string_view cci = sentinel::trim_ascii(cinner.substr(1U));
                std::size_t cne = 0U;
                while (cne < cci.size() && std::isspace(static_cast<unsigned char>(cci[cne])) == 0 && cci[cne] != '/') ++cne;
                const std::string ctag = sentinel::to_lower_ascii(cci.substr(0U, cne));
                if (ctag == "table" && nested_table_depth > 0) {
                    --nested_table_depth;
                } else if (nested_table_depth == 0) {
                    const bool end_sec = (ctag == "thead" || ctag == "tbody" || ctag == "tfoot");
                    if (ctag == own_tag) {
                        content_end = clt;
                        next_pos = cgt + 1U;
                        break;
                    }
                    if ((!is_section && end_sec) || (!is_section && !is_row && ctag == "tr")) {
                        content_end = clt;
                        next_pos = clt;
                        break;
                    }
                }
            } else if (!cinner.empty() && std::isalpha(static_cast<unsigned char>(cinner[0])) != 0) {
                const SubTagInfo cst = parse_sub_start_tag(cinner);
                const std::string ctag = sentinel::to_lower_ascii(cst.raw_name);
                if (ctag == "script" || ctag == "style") {
                    const std::size_t cp = find_closing_raw_tag(table_inner, cgt + 1U, ctag);
                    const std::size_t sgt = (cp < table_inner.size()) ? table_inner.find('>', cp) : std::string_view::npos;
                    scan = (sgt == std::string_view::npos) ? table_inner.size() : (sgt + 1U);
                    continue;
                }
                if (ctag == "table" && !cst.self_closing) {
                    ++nested_table_depth;
                } else if (nested_table_depth == 0) {
                    const bool open_sec = (ctag == "thead" || ctag == "tbody" || ctag == "tfoot");
                    if (open_sec || (!is_section && ctag == "tr") ||
                        (!is_section && !is_row && (ctag == "td" || ctag == "th"))) {
                        content_end = clt;
                        next_pos = clt;
                        break;
                    }
                }
            }
            scan = cgt + 1U;
        }
        return {content_end, next_pos};
    };

    const bool in_art_or_main = ctx.in_article || ctx.in_main;
    std::size_t pos = 0U;
    while (pos < table_inner.size()) {
        const std::size_t lt = table_inner.find('<', pos);
        if (lt == std::string_view::npos || lt + 1U >= table_inner.size()) break;
        if (table_inner.substr(lt, 4U) == "<!--") {
            const std::size_t ec = table_inner.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? table_inner.size() : (ec + 3U);
            continue;
        }
        const std::size_t gt = find_tag_end(table_inner, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw_inner = table_inner.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty() || raw_inner[0] == '!' || raw_inner[0] == '?') continue;

        if (raw_inner[0] == '/') {
            const std::string_view ci = sentinel::trim_ascii(raw_inner.substr(1U));
            std::size_t ne = 0U;
            while (ne < ci.size() && std::isspace(static_cast<unsigned char>(ci[ne])) == 0 && ci[ne] != '/') ++ne;
            const std::string tag = sentinel::to_lower_ascii(ci.substr(0U, ne));
            if (tag == "thead") {
                flush_row();
                in_thead = false;
            } else if (tag == "tbody" || tag == "tfoot" || tag == "tr") {
                flush_row();
            }
            continue;
        }

        CherryTagAttrs attrs;
        const CherryStartTag st = parse_cherry_start_tag(raw_inner, &attrs);
        const std::string tag = sentinel::to_lower_ascii(st.raw_name);
        if (tag == "script" || tag == "style") {
            const std::size_t cp = find_closing_raw_tag(table_inner, pos, tag);
            const std::size_t cgt = (cp < table_inner.size()) ? table_inner.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? table_inner.size() : (cgt + 1U);
            continue;
        }
        if (is_cherry_dropped_subtree_tag(tag)) {
            const bool self_closing =
                is_void_tag(tag) || (st.self_closing && !is_non_self_closing_html_tag(tag));
            if (!self_closing) pos = skip_nested_element(table_inner, pos, tag);
            continue;
        }
        if (tag == "thead" || tag == "tbody" || tag == "tfoot") {
            flush_row();
            if (is_element_hidden(tag, attrs, in_art_or_main, false)) {
                if (!st.self_closing) {
                    const auto [sec_end, next_pos] = find_table_boundary(pos, tag, true, false);
                    const std::string_view sec_frag = table_inner.substr(pos, sec_end - pos);
                    if (is_element_hidden(tag, attrs, in_art_or_main, fragment_contains_media_tag(sec_frag))) {
                        pos = next_pos;
                        continue;
                    }
                } else {
                    continue;
                }
            }
            in_thead = (tag == "thead");
            continue;
        }
        if (tag == "tr") {
            flush_row();
            if (is_element_hidden(tag, attrs, in_art_or_main, false)) {
                if (!st.self_closing) {
                    const auto [row_end, next_pos] = find_table_boundary(pos, tag, false, true);
                    const std::string_view row_frag = table_inner.substr(pos, row_end - pos);
                    if (is_element_hidden(tag, attrs, in_art_or_main, fragment_contains_media_tag(row_frag))) {
                        pos = next_pos;
                        continue;
                    }
                } else {
                    continue;
                }
            }
            in_row = true;
            cur_row.in_thead = in_thead;
            continue;
        }
        if (tag == "th" || tag == "td") {
            const std::size_t cell_start = pos;
            const auto [cell_end, next_pos] = find_table_boundary(pos, tag, false, false);
            const std::string_view cell_frag = table_inner.substr(cell_start, cell_end - cell_start);
            if (is_element_hidden(tag, attrs, in_art_or_main, fragment_contains_media_tag(cell_frag))) {
                pos = next_pos;
                continue;
            }
            if (!in_row) {
                in_row = true;
                cur_row.in_thead = in_thead;
            }
            FragmentContext cell_ctx = ctx;
            cell_ctx.in_heading = false;
            cell_ctx.allow_block_p = false;
            cell_ctx.cell_block_br = true;
            SanitizedFragmentResult cell_res = sanitize_html_fragment(
                cell_frag, table_base_offset + cell_start, cell_ctx);
            res.link_char_count += cell_res.link_char_count;
            if (cell_res.has_math) res.has_math = true;
            for (auto& im : cell_res.images) res.images.push_back(std::move(im));
            for (auto& ln : cell_res.links) res.links.push_back(std::move(ln));
            CleanCell cell;
            cell.is_th = (tag == "th" || in_thead);
            cell.colspan = parse_span_num(attrs.colspan);
            cell.rowspan = parse_span_num(attrs.rowspan);
            cell.html = std::string(sentinel::trim_ascii(cell_res.clean_html));
            cell.text = std::move(cell_res.plain_text);
            cur_row.cells.push_back(std::move(cell));
            pos = next_pos;
        }
    }
    flush_row();
    if (rows.empty()) return res;

    std::vector<const CleanRow*> head_rows;
    std::vector<const CleanRow*> body_rows;
    for (std::size_t i = 0U; i < rows.size(); ++i) {
        bool all_th = !rows[i].cells.empty();
        for (const auto& c : rows[i].cells) {
            if (!c.is_th) {
                all_th = false;
                break;
            }
        }
        if (rows[i].in_thead || (i == 0U && all_th)) head_rows.push_back(&rows[i]);
        else body_rows.push_back(&rows[i]);
    }

    auto emit_row_html = [&](const CleanRow& r) {
        res.clean_html.append("<tr>");
        for (std::size_t ci = 0U; ci < r.cells.size(); ++ci) {
            const auto& c = r.cells[ci];
            const std::string_view ctag = c.is_th ? "th" : "td";
            res.clean_html.push_back('<');
            res.clean_html.append(ctag);
            if (c.colspan > 1U) {
                res.clean_html.append(" colspan=\"");
                res.clean_html.append(std::to_string(c.colspan));
                res.clean_html.push_back('"');
            }
            if (c.rowspan > 1U) {
                res.clean_html.append(" rowspan=\"");
                res.clean_html.append(std::to_string(c.rowspan));
                res.clean_html.push_back('"');
            }
            res.clean_html.push_back('>');
            res.clean_html.append(c.html);
            res.clean_html.append("</");
            res.clean_html.append(ctag);
            res.clean_html.push_back('>');
            if (ci > 0U) res.plain_text.append(" | ");
            res.plain_text.append(c.text);
        }
        res.clean_html.append("</tr>");
        res.plain_text.push_back('\n');
    };

    if (!head_rows.empty()) {
        res.clean_html.append("<thead>");
        for (const CleanRow* r : head_rows) emit_row_html(*r);
        res.clean_html.append("</thead>");
    }
    if (!body_rows.empty()) {
        res.clean_html.append("<tbody>");
        for (const CleanRow* r : body_rows) emit_row_html(*r);
        res.clean_html.append("</tbody>");
    }
    res.plain_text = normalize_whitespace(res.plain_text, true);
    return res;
}

}

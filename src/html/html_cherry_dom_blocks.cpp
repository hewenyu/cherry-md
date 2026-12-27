#include "html_cherry_dom_state.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sentinel/html/html_features.hpp"
#include "sentinel/html/html_media_links.hpp"
#include "sentinel/html/html_table_code.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html::detail {

namespace {

std::uint8_t heading_level_for(HtmlTagKind k) noexcept {
    switch (k) {
        case HtmlTagKind::h1: return 1U;
        case HtmlTagKind::h2: return 2U;
        case HtmlTagKind::h3: return 3U;
        case HtmlTagKind::h4: return 4U;
        case HtmlTagKind::h5: return 5U;
        case HtmlTagKind::h6: return 6U;
        default: return 0U;
    }
}

struct FigureSegment {
    bool is_caption{false};
    std::size_t rel_offset{0U};
    std::string_view slice{};
};

std::vector<FigureSegment> split_figure_segments(
    std::string_view fig_inner,
    bool in_article_or_main) {
    std::vector<FigureSegment> segs;
    std::size_t body_start = 0U;
    std::size_t scan = 0U;
    while (scan < fig_inner.size()) {
        const std::size_t flt = fig_inner.find('<', scan);
        if (flt == std::string_view::npos) break;
        const std::size_t fgt = find_tag_end(fig_inner, flt + 1U);
        if (fgt == std::string_view::npos) break;
        const std::string_view finner = fig_inner.substr(flt + 1U, fgt - flt - 1U);
        if (!finner.empty() && std::isalpha(static_cast<unsigned char>(finner[0])) != 0) {
            CherryTagAttrs cap_attrs;
            const CherryStartTag fst = parse_cherry_start_tag(finner, &cap_attrs);
            if (ascii_iequals(fst.raw_name, "figcaption") && !fst.self_closing) {
                if (flt > body_start) {
                    segs.push_back(FigureSegment{false, body_start, fig_inner.substr(body_start, flt - body_start)});
                }
                const std::size_t cstart = fgt + 1U;
                const std::size_t cend = skip_nested_element(fig_inner, cstart, "figcaption");
                const std::size_t cinner_end = find_inner_end_before_close(fig_inner, cstart, cend);
                const std::string_view cslice = fig_inner.substr(cstart, cinner_end - cstart);
                if (!is_element_hidden("figcaption", cap_attrs, in_article_or_main,
                                       fragment_contains_media_tag(cslice))) {
                    segs.push_back(FigureSegment{true, cstart, cslice});
                }
                scan = cend;
                body_start = cend;
                continue;
            }
        }
        scan = fgt + 1U;
    }
    if (body_start < fig_inner.size()) {
        segs.push_back(FigureSegment{false, body_start, fig_inner.substr(body_start)});
    }
    return segs;
}

std::size_t find_table_elem_skip_pos(
    std::string_view frag,
    std::size_t start_pos,
    std::string_view own_tag) {
    const bool is_section = (own_tag == "thead" || own_tag == "tbody" || own_tag == "tfoot");
    const bool is_row = (own_tag == "tr");
    std::size_t scan = start_pos;
    int nested_table_depth = 0;
    while (scan < frag.size()) {
        const std::size_t lt = frag.find('<', scan);
        if (lt == std::string_view::npos || lt + 1U >= frag.size()) return frag.size();
        if (frag.substr(lt, 4U) == "<!--") {
            const std::size_t ec = frag.find("-->", lt + 4U);
            scan = (ec == std::string_view::npos) ? frag.size() : (ec + 3U);
            continue;
        }
        const std::size_t gt = find_tag_end(frag, lt + 1U);
        if (gt == std::string_view::npos) return frag.size();
        const std::string_view inner = frag.substr(lt + 1U, gt - lt - 1U);
        if (!inner.empty() && inner[0] == '/') {
            const std::string_view ci = sentinel::trim_ascii(inner.substr(1U));
            std::size_t ne = 0U;
            while (ne < ci.size() && std::isspace(static_cast<unsigned char>(ci[ne])) == 0 && ci[ne] != '/') ++ne;
            const std::string ctag = sentinel::to_lower_ascii(ci.substr(0U, ne));
            if (ctag == "table" && nested_table_depth > 0) {
                --nested_table_depth;
            } else if (nested_table_depth == 0) {
                if (ctag == own_tag) return gt + 1U;
                const bool end_sec = (ctag == "thead" || ctag == "tbody" || ctag == "tfoot");
                if ((!is_section && end_sec) || (!is_section && !is_row && ctag == "tr")) return lt;
            }
        } else if (!inner.empty() && std::isalpha(static_cast<unsigned char>(inner[0])) != 0) {
            const SubTagInfo st = parse_sub_start_tag(inner);
            const std::string ctag = sentinel::to_lower_ascii(st.raw_name);
            if (ctag == "script" || ctag == "style") {
                const std::size_t cp = find_closing_raw_tag(frag, gt + 1U, ctag);
                const std::size_t sgt = (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
                scan = (sgt == std::string_view::npos) ? frag.size() : (sgt + 1U);
                continue;
            }
            if (ctag == "table" && !st.self_closing) {
                ++nested_table_depth;
            } else if (nested_table_depth == 0) {
                const bool open_sec = (ctag == "thead" || ctag == "tbody" || ctag == "tfoot");
                if (open_sec || (!is_section && ctag == "tr") ||
                    (!is_section && !is_row && (ctag == "td" || ctag == "th"))) {
                    return lt;
                }
            }
        }
        scan = gt + 1U;
    }
    return frag.size();
}

std::string prune_hidden_subtrees_for_cherry(
    std::string_view inner_html,
    bool in_article_or_main,
    bool is_table_inner) {
    std::string out;
    out.reserve(inner_html.size());
    std::size_t pos = 0U;
    while (pos < inner_html.size()) {
        const std::size_t lt = inner_html.find('<', pos);
        const std::size_t text_end = (lt == std::string_view::npos) ? inner_html.size() : lt;
        if (text_end > pos) out.append(inner_html.substr(pos, text_end - pos));
        if (lt == std::string_view::npos) break;
        if (lt + 1U >= inner_html.size()) {
            out.push_back('<');
            break;
        }
        if (inner_html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = inner_html.find("-->", lt + 4U);
            const std::size_t next = (ec == std::string_view::npos) ? inner_html.size() : (ec + 3U);
            out.append(inner_html.substr(lt, next - lt));
            pos = next;
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(inner_html[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            out.push_back('<');
            pos = lt + 1U;
            continue;
        }
        const std::size_t gt = find_tag_end(inner_html, lt + 1U);
        if (gt == std::string_view::npos) {
            out.append(inner_html.substr(lt));
            break;
        }
        const std::string_view raw_inner = inner_html.substr(lt + 1U, gt - lt - 1U);
        const std::size_t after_gt = gt + 1U;
        if (raw_inner.empty() || raw_inner[0] == '/' || raw_inner[0] == '!' || raw_inner[0] == '?') {
            out.append(inner_html.substr(lt, after_gt - lt));
            pos = after_gt;
            continue;
        }
        CherryTagAttrs attrs;
        const CherryStartTag st = parse_cherry_start_tag(raw_inner, &attrs);
        const std::string tag = sentinel::to_lower_ascii(st.raw_name);
        const bool self_closing =
            is_void_tag(tag) || (st.self_closing && !is_non_self_closing_html_tag(tag));
        if (tag == "script" || tag == "style") {
            const std::size_t cp = find_closing_raw_tag(inner_html, after_gt, tag);
            const std::size_t cgt = (cp < inner_html.size()) ? inner_html.find('>', cp) : std::string_view::npos;
            const std::size_t next = (cgt == std::string_view::npos) ? inner_html.size() : (cgt + 1U);
            out.append(inner_html.substr(lt, next - lt));
            pos = next;
            continue;
        }
        if (is_element_hidden(tag, attrs, in_article_or_main, false)) {
            if (self_closing) {
                pos = after_gt;
            } else if (is_table_inner &&
                       (tag == "thead" || tag == "tbody" || tag == "tfoot" ||
                        tag == "tr" || tag == "td" || tag == "th")) {
                pos = find_table_elem_skip_pos(inner_html, after_gt, tag);
            } else {
                pos = skip_nested_element(inner_html, after_gt, tag);
            }
            continue;
        }
        out.append(inner_html.substr(lt, after_gt - lt));
        pos = after_gt;
    }
    return out;
}

}

void CherryDomParser::handle_head_meta(const CherryTagAttrs& attrs) {
    const std::string decoded_content =
        normalize_whitespace(decode_html_entities(attrs.base.content), false);
    if (decoded_content.empty()) return;
    if ((is_meta_author_key(attrs.base.name) || is_meta_author_key(attrs.base.property) ||
         ascii_iequals(attrs.base.itemprop, "author")) &&
        (doc.metadata.author.empty() ||
         (doc.metadata.author_from_json_ld && !doc.metadata.json_ld_author_from_article)) &&
        !looks_like_http_url(decoded_content)) {
        doc.metadata.author = decoded_content;
        doc.metadata.author_from_json_ld = false;
    } else if (ascii_iequals(attrs.base.name, "description") && doc.metadata.description.empty()) {
        doc.metadata.description = decoded_content;
    } else if ((ascii_iequals(attrs.base.property, "og:title") ||
                ascii_iequals(attrs.base.itemprop, "headline")) &&
               doc.metadata.og_title.empty()) {
        doc.metadata.og_title = decoded_content;
    } else if (ascii_iequals(attrs.base.property, "og:site_name") && doc.metadata.site_name.empty()) {
        doc.metadata.site_name = decoded_content;
    } else if (ascii_iequals(attrs.base.property, "og:type")) {
        if (contains_ci(decoded_content, "article")) doc.metadata.has_og_article = true;
        else if (contains_ci(decoded_content, "product")) doc.metadata.has_og_product = true;
    } else if ((is_meta_date_key(attrs.base.property) || is_meta_date_key(attrs.base.name) ||
                ascii_iequals(attrs.base.itemprop, "datepublished") ||
                ascii_iequals(attrs.base.itemprop, "datecreated")) &&
               (doc.metadata.published_at.empty() ||
                (doc.metadata.published_at_from_json_ld &&
                 !doc.metadata.json_ld_published_at_from_article))) {
        doc.metadata.published_at = decoded_content;
        doc.metadata.published_at_from_json_ld = false;
    } else if (contains_ci(attrs.base.property, "product:price")) {
        ++doc.metadata.price_marker_count;
    }
}

void CherryDomParser::handle_head_link(
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t pos) {
    if (ascii_iequals(attrs.base.rel, "canonical") && doc.metadata.canonical_url.empty()) {
        doc.metadata.canonical_url = std::string(attrs.base.href);
        return;
    }
    if (attrs.base.href.empty() || attrs.base.rel.empty()) return;
    const std::string resolved = sanitize_html_url(attrs.base.href, doc.effective_base_url, false);
    if (resolved.empty()) return;
    HtmlLink lnk;
    lnk.resolved_url = resolved;
    lnk.rel = std::string(attrs.base.rel);
    lnk.raw_byte_offset = lt;
    lnk.raw_byte_end = pos;
    lnk.from_head_link_tag = true;
    lnk.anchor_block_index = 0U;
    bool rp = false;
    bool rn = false;
    bool rt = false;
    parse_w3c_rel_tokens(lnk.rel, rp, rn, rt);
    classify_link_navigation_cues(
        {}, lnk.rel, lnk.is_prev_cue, lnk.is_next_cue, lnk.is_toc_cue, lnk.resolved_url);
    if (rp || rn || rt || lnk.is_prev_cue || lnk.is_next_cue || lnk.is_toc_cue) {
        doc.links.push_back(std::move(lnk));
    }
}

void CherryDomParser::handle_iframe(
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t& pos,
    bool self_closing) {
    const std::size_t close_end = self_closing ? pos : skip_nested_element(html, pos, "iframe");
    const std::string safe_src = sanitize_html_url(attrs.base.src, doc.effective_base_url, false);
    if (!safe_src.empty() && is_allowed_demo_iframe_url(safe_src)) {
        flush_current(lt, false);
        std::string cap = normalize_whitespace(
            decode_html_entities(
                !attrs.base.title_attr.empty() ? attrs.base.title_attr : attrs.base.aria_label),
            false);
        const std::string label = cap.empty() ? safe_src : cap;
        EmitItemSpec spec;
        spec.kind = CherryItemKind::demo_block;
        spec.tag = HtmlTagKind::div;
        spec.plain = label;
        spec.clean_html = "<p><a href=\"" + escape_html_attr(safe_src) + "\">" +
                          escape_html_text(label) + "</a></p>";
        spec.caption = std::move(cap);
        spec.raw_start = lt;
        spec.raw_end = close_end;
        spec.link_chars = count_non_ws_codepoints(label);
        spec.leaf_tag = "iframe";
        spec.leaf_cls = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
        spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
        spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
        spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
        emit_item(std::move(spec));
    }
    pos = close_end;
}

void CherryDomParser::handle_math_container(
    const std::string& tag_name,
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t& pos,
    bool self_closing) {
    const std::size_t close_end = self_closing ? pos : skip_nested_element(html, pos, tag_name);
    const std::size_t inner_end = find_inner_end_before_close(html, pos, close_end);
    bool is_disp = is_display_math_container(tag_name, attrs.base.cls, attrs.display);
    const std::string tex = extract_math_tex(
        html.substr(pos, inner_end - pos),
        attrs.alttext, attrs.data_latex, attrs.data_tex, attrs.display, is_disp);
    if (!tex.empty()) {
        if (is_disp) {
            flush_current(lt, false);
            EmitItemSpec spec;
            spec.kind = CherryItemKind::math_block;
            spec.tag = HtmlTagKind::div;
            spec.plain = tex;
            spec.clean_html = escape_html_text(tex);
            spec.has_math = true;
            spec.raw_start = lt;
            spec.raw_end = close_end;
            spec.leaf_tag = tag_name;
            spec.leaf_cls = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
            emit_item(std::move(spec));
        } else {
            begin_current_run(lt);
            cur_end = close_end;
            cur_has_math = true;
            cur_plain.append(tex);
            cur_clean_html.append("<span data-sentinel-math=\"inline\">");
            cur_clean_html.append(escape_html_text(tex));
            cur_clean_html.append("</span>");
        }
    }
    pos = close_end;
}

void CherryDomParser::handle_img(
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t pos) {
    RawImgAttrs rimg{
        attrs.base.src, attrs.base.srcset, attrs.base.data_original, attrs.base.data_lazy_src,
        attrs.base.data_src, attrs.base.data_actualsrc, attrs.base.data_echo, attrs.base.data_url,
        attrs.base.data_lazyload, attrs.base.data_srcset, pending_picture_srcset,
        attrs.base.alt, attrs.base.width, attrs.base.height, attrs.base.cls, attrs.base.id};
    const auto cls_toks = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
    HtmlImage img = build_html_image(
        rimg, doc.effective_base_url, lt, pos,
        static_cast<std::uint16_t>(std::min<std::size_t>(stack.size() + 1U, 65535U)),
        build_dom_path("img", cls_toks.empty() ? std::string_view{} : std::string_view(cls_toks[0])),
        article_depth > 0, main_depth > 0, nav_aside_depth > 0, header_footer_depth > 0);
    img.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
    img.anchor_block_index = static_cast<std::uint32_t>(doc.items.size());
    img.class_tokens = cls_toks;
    img.is_data_uri = contains_ci(attrs.base.src, "data:");
    img.resolved_url = sanitize_html_url(img.resolved_url, doc.effective_base_url, false);
    if (!is_valid_content_image(img, attrs.base.cls, attrs.base.id)) return;

    doc.images.push_back(img);
    const bool inside_inline_holder =
        has_active_inline_ancestor() ||
        (!stack.empty() &&
         (stack.back().tag == "p" || stack.back().tag == "li" || stack.back().tag == "a" ||
          stack.back().tag == "span" || stack.back().tag == "picture" ||
          stack.back().tag == "figcaption" || stack.back().tag == "summary" ||
          stack.back().tag == "dt" || stack.back().tag == "dd" ||
          heading_level_for(stack.back().kind) > 0U || !cur_open_inline_tags.empty()));
    if (!inside_inline_holder && cur_plain.empty() && cur_images.empty()) {
        EmitItemSpec spec;
        spec.kind = CherryItemKind::figure_or_image;
        spec.tag = HtmlTagKind::unknown;
        spec.plain = img.alt;
        spec.clean_html = "<img src=\"" + escape_html_attr(img.resolved_url) + "\" alt=\"" +
                          escape_html_attr(img.alt) + "\">";
        spec.imgs.push_back(std::move(img));
        spec.raw_start = lt;
        spec.raw_end = pos;
        spec.leaf_tag = "img";
        spec.leaf_cls = cls_toks;
        spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
        spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
        spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
        emit_item(std::move(spec));
    } else {
        begin_current_run(lt);
        cur_end = pos;
        cur_clean_html.append("<img src=\"");
        cur_clean_html.append(escape_html_attr(img.resolved_url));
        cur_clean_html.append("\" alt=\"");
        cur_clean_html.append(escape_html_attr(img.alt));
        cur_clean_html.append("\">");
        cur_images.push_back(std::move(img));
    }
}

bool CherryDomParser::handle_figure(
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t& pos) {
    flush_current(lt, false);
    const std::size_t close_end = skip_nested_element(html, pos, "figure");
    const std::size_t inner_end = find_inner_end_before_close(html, pos, close_end);
    const std::string_view fig_inner = html.substr(pos, inner_end - pos);
    if (fragment_contains_figure_block_tag(fig_inner)) return false;

    const auto segs = split_figure_segments(fig_inner, article_depth > 0 || main_depth > 0);
    const auto cls_toks = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
    const auto fctx = make_frag_context(
        "figure", cls_toks.empty() ? std::string_view{} : std::string_view(cls_toks[0]));

    std::string fig_html;
    std::string body_plain;
    std::string cap_plain;
    std::vector<HtmlImage> all_images;
    std::vector<HtmlLink> local_links;
    std::size_t link_chars = 0U;
    bool has_math = false;

    for (const auto& seg : segs) {
        SanitizedFragmentResult sres = sanitize_html_fragment(seg.slice, pos + seg.rel_offset, fctx);
        for (auto& im : sres.images) all_images.push_back(std::move(im));
        for (auto& ln : sres.links) local_links.push_back(std::move(ln));
        link_chars += sres.link_char_count;
        if (sres.has_math) has_math = true;
        const std::string trimmed_html = std::string(sentinel::trim_ascii(sres.clean_html));
        if (seg.is_caption) {
            if (!trimmed_html.empty()) {
                fig_html.append("<figcaption>");
                fig_html.append(trimmed_html);
                fig_html.append("</figcaption>");
            }
            if (!sres.plain_text.empty()) {
                if (!cap_plain.empty()) cap_plain.push_back(' ');
                cap_plain.append(sres.plain_text);
            }
        } else {
            if (!trimmed_html.empty()) {
                std::vector<std::string> wrapped_tags;
                for (const auto& nd : stack) {
                    if (nd.clean_inline_tag.empty()) continue;
                    if (nd.clean_inline_tag == "a") {
                        if (nd.clean_inline_href.empty() || !sres.links.empty()) continue;
                        fig_html.append("<a href=\"");
                        fig_html.append(escape_html_attr(nd.clean_inline_href));
                        fig_html.append("\">");
                    } else {
                        fig_html.push_back('<');
                        fig_html.append(nd.clean_inline_tag);
                        fig_html.push_back('>');
                    }
                    wrapped_tags.push_back(nd.clean_inline_tag);
                }
                fig_html.append(trimmed_html);
                for (auto wit = wrapped_tags.rbegin(); wit != wrapped_tags.rend(); ++wit) {
                    fig_html.append("</");
                    fig_html.append(*wit);
                    fig_html.push_back('>');
                }
            }
            if (!sres.plain_text.empty()) {
                if (!body_plain.empty()) body_plain.push_back(' ');
                body_plain.append(sres.plain_text);
            }
        }
    }

    if (all_images.empty()) return false;

    for (const auto& im : all_images) doc.images.push_back(im);
    for (auto& ln : local_links) doc.links.push_back(std::move(ln));
    EmitItemSpec spec;
    spec.kind = CherryItemKind::figure_or_image;
    spec.tag = HtmlTagKind::unknown;
    spec.plain = !cap_plain.empty()
        ? cap_plain
        : (!body_plain.empty() ? body_plain : all_images[0].alt);
    spec.clean_html = std::move(fig_html);
    spec.caption = std::move(cap_plain);
    spec.imgs = std::move(all_images);
    spec.has_math = has_math;
    spec.raw_start = lt;
    spec.raw_end = close_end;
    spec.link_chars = link_chars;
    spec.leaf_tag = "figure";
    spec.leaf_cls = cls_toks;
    spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
    spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
    spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
    emit_item(std::move(spec));
    pos = close_end;
    return true;
}

void CherryDomParser::handle_pre(
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t& pos) {
    flush_current(lt, false);
    const std::size_t close_end = skip_nested_element(html, pos, "pre");
    const std::size_t inner_end = find_inner_end_before_close(html, pos, close_end);
    std::string pruned = prune_hidden_subtrees_for_cherry(
        html.substr(pos, inner_end - pos), article_depth > 0 || main_depth > 0, false);
    pruned.append("</pre>");
    const std::string_view parent_cls =
        stack.empty() ? std::string_view{} : std::string_view(stack.back().raw_cls);
    const ExtractedPreResult pre_res = parse_pre_subtree(
        pruned, 0U, attrs.base.cls, attrs.base.data_lang, attrs.base.data_language, parent_cls, true);
    if (!pre_res.code_text.empty()) {
        EmitItemSpec spec;
        spec.kind = CherryItemKind::code_block;
        spec.tag = HtmlTagKind::pre;
        spec.plain = pre_res.code_text;
        spec.clean_html = escape_html_text(pre_res.code_text);
        spec.code_lang = pre_res.code_language;
        spec.raw_start = lt;
        spec.raw_end = close_end;
        spec.leaf_tag = "pre";
        spec.leaf_cls = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
        spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
        spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
        spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
        emit_item(std::move(spec));
    }
    pos = close_end;
}

bool CherryDomParser::handle_table(
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t& pos) {
    flush_current(lt, false);
    const std::size_t close_end = skip_nested_element(html, pos, "table");
    const std::size_t inner_end = find_inner_end_before_close(html, pos, close_end);
    std::string pruned = prune_hidden_subtrees_for_cherry(
        html.substr(pos, inner_end - pos), article_depth > 0 || main_depth > 0, true);
    pruned.append("</table>");
    const std::string_view parent_cls =
        stack.empty() ? std::string_view{} : std::string_view(stack.back().raw_cls);
    const ExtractedTableResult tbl_res = parse_table_subtree(
        pruned, 0U, attrs.base.cls, attrs.base.id, parent_cls, attrs.base.role, true);
    if (tbl_res.is_layout_table) return false;

    const auto cls_toks = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
    if (tbl_res.is_code_gutter_table) {
        if (!tbl_res.content.empty()) {
            EmitItemSpec spec;
            spec.kind = CherryItemKind::code_block;
            spec.tag = HtmlTagKind::pre;
            spec.plain = tbl_res.content;
            spec.clean_html = escape_html_text(tbl_res.content);
            spec.code_lang = tbl_res.code_language;
            spec.raw_start = lt;
            spec.raw_end = close_end;
            spec.leaf_tag = "table";
            spec.leaf_cls = cls_toks;
            spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
            spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
            spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
            emit_item(std::move(spec));
        }
    } else {
        const auto fctx = make_frag_context(
            "table", cls_toks.empty() ? std::string_view{} : std::string_view(cls_toks[0]));
        SanitizedFragmentResult tres =
            sanitize_data_table_fragment(html.substr(pos, inner_end - pos), pos, fctx);
        if (!tres.clean_html.empty()) {
            for (const auto& im : tres.images) doc.images.push_back(im);
            for (auto& ln : tres.links) doc.links.push_back(std::move(ln));
            EmitItemSpec spec;
            spec.kind = CherryItemKind::data_table;
            spec.tag = HtmlTagKind::table;
            spec.plain = std::move(tres.plain_text);
            spec.clean_html = std::move(tres.clean_html);
            spec.imgs = std::move(tres.images);
            spec.has_math = tres.has_math;
            spec.raw_start = lt;
            spec.raw_end = close_end;
            spec.link_chars = tres.link_char_count;
            spec.leaf_tag = "table";
            spec.leaf_cls = cls_toks;
            spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
            spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
            spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
            emit_item(std::move(spec));
        }
    }
    pos = close_end;
    return true;
}

bool CherryDomParser::handle_demo_box(
    const std::string& tag_name,
    const CherryTagAttrs& attrs,
    std::size_t lt,
    std::size_t& pos,
    bool demo_by_class) {
    const std::size_t close_end = skip_nested_element(html, pos, tag_name);
    const std::size_t inner_end = find_inner_end_before_close(html, pos, close_end);
    const std::string_view dinner = html.substr(pos, inner_end - pos);
    const bool compact_demo =
        dinner.size() <= 8192U && !fragment_contains_major_layout_tag(dinner) &&
        (demo_by_class ||
         (dinner.size() <= 2048U && !contains_ci(dinner, "<p>") && !contains_ci(dinner, "<p ")));
    if (!compact_demo) return false;

    flush_current(lt, false);
    const auto cls_toks = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
    auto fctx = make_frag_context(
        tag_name, cls_toks.empty() ? std::string_view{} : std::string_view(cls_toks[0]));
    fctx.allow_block_p = true;
    fctx.allow_demo_iframe = true;
    SanitizedFragmentResult dres = sanitize_html_fragment(dinner, pos, fctx);
    if (!dres.plain_text.empty() || !dres.images.empty()) {
        for (const auto& im : dres.images) doc.images.push_back(im);
        for (auto& ln : dres.links) doc.links.push_back(std::move(ln));
        EmitItemSpec spec;
        spec.kind = CherryItemKind::demo_block;
        spec.tag = HtmlTagKind::div;
        spec.plain = std::move(dres.plain_text);
        spec.clean_html = std::string(sentinel::trim_ascii(dres.clean_html));
        spec.imgs = std::move(dres.images);
        spec.has_math = dres.has_math;
        spec.raw_start = lt;
        spec.raw_end = close_end;
        spec.link_chars = dres.link_char_count;
        spec.leaf_tag = tag_name;
        spec.leaf_cls = cls_toks;
        spec.leaf_boiler = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
        spec.leaf_content = matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id);
        spec.leaf_comment = has_comment_class_hint(attrs.base.cls, attrs.base.id);
        emit_item(std::move(spec));
    }
    pos = close_end;
    return true;
}

void CherryDomParser::finalize_document() {
    finalize_cherry_dom_topology(doc, item_ancestor_paths);

    if (!doc.metadata.json_ld_author.empty() &&
        (doc.metadata.author.empty() || doc.metadata.author_from_json_ld)) {
        doc.metadata.author = doc.metadata.json_ld_author;
        doc.metadata.author_from_json_ld = true;
    }
    if (!doc.metadata.json_ld_published_at.empty() &&
        (doc.metadata.published_at.empty() || doc.metadata.published_at_from_json_ld)) {
        doc.metadata.published_at = doc.metadata.json_ld_published_at;
        doc.metadata.published_at_from_json_ld = true;
    }

    const std::string_view ref_title = !doc.metadata.og_title.empty()
        ? std::string_view(doc.metadata.og_title)
        : (!doc.metadata.json_ld_headline.empty()
               ? std::string_view(doc.metadata.json_ld_headline)
               : std::string_view(doc.metadata.title));
    if (!ref_title.empty()) {
        for (auto& item : doc.items) {
            item.title_overlap_ratio = compute_title_overlap_ratio(item.plain_text, ref_title);
        }
    }

    if (doc.total_text_chars == 0U) doc.detected_language = "unknown";
    else if (doc.total_cjk_chars * 5U >= doc.total_text_chars) doc.detected_language = "zh";
    else if (doc.total_ascii_words > 0U) doc.detected_language = "en";
    else doc.detected_language = "unknown";
}

std::string CherryDomParser::current_semantic_tag() const {
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (it->tag == "dt" || it->tag == "dd" || it->tag == "summary" || it->tag == "figcaption") {
            return it->tag;
        }
        if (it->tag == "dl" || it->tag == "details" || it->tag == "ul" ||
            it->tag == "ol" || it->tag == "li" || it->tag == "blockquote" ||
            it->tag == "figure" || it->is_admonition_quote) {
            return {};
        }
    }
    return {};
}

std::vector<CherryContainerFrame> CherryDomParser::snapshot_container_stack() const {
    std::vector<CherryContainerFrame> out;
    std::size_t ls_idx = 0U;
    for (std::size_t i = 0U; i < stack.size(); ++i) {
        const auto& nd = stack[i];
        if (nd.tag == "ul" || nd.tag == "ol") {
            CherryContainerFrame fr;
            fr.kind = (nd.tag == "ol") ? CherryContainerKind::ol : CherryContainerKind::ul;
            fr.node_id = nd.node_id;
            while (ls_idx < list_states.size() && list_states[ls_idx].list_node_id != nd.node_id) {
                ++ls_idx;
            }
            if (ls_idx < list_states.size()) {
                fr.start = list_states[ls_idx].start;
                fr.ordinal = list_states[ls_idx].current_ordinal;
                fr.sub_slot_id = list_states[ls_idx].current_li_node_id;
                ++ls_idx;
            }
            out.push_back(fr);
        } else if (nd.tag == "dl") {
            CherryContainerFrame fr;
            fr.kind = CherryContainerKind::dl;
            fr.node_id = nd.node_id;
            for (std::size_t j = i + 1U; j < stack.size(); ++j) {
                if (stack[j].tag == "dl") break;
                if (stack[j].tag == "dd") {
                    fr.sub_slot_id = stack[j].node_id;
                    break;
                }
            }
            out.push_back(fr);
        } else if (nd.tag == "details") {
            out.push_back(CherryContainerFrame{CherryContainerKind::details, nd.node_id, 0U, 1U, 1U});
        } else if (nd.tag == "blockquote" || nd.is_admonition_quote) {
            out.push_back(CherryContainerFrame{CherryContainerKind::blockquote, nd.node_id, 0U, 1U, 1U});
        } else if (nd.tag == "figure") {
            out.push_back(CherryContainerFrame{CherryContainerKind::figure, nd.node_id, 0U, 1U, 1U});
        }
    }
    return out;
}

bool CherryDomParser::has_active_inline_ancestor() const noexcept {
    for (const auto& nd : stack) {
        if (!nd.clean_inline_tag.empty()) return true;
    }
    return false;
}

void CherryDomParser::begin_current_run(std::size_t start_offset) {
    if (cur_run_started) return;
    cur_run_started = true;
    cur_start = start_offset;
    if (in_list_item_now() && cur_list_stack.empty()) {
        cur_list_stack = snapshot_list_stack();
    }
    if (cur_container_stack.empty()) {
        cur_container_stack = snapshot_container_stack();
    }
    if (cur_open_inline_tags.empty()) {
        for (const auto& nd : stack) {
            if (nd.clean_inline_tag.empty()) continue;
            if (nd.clean_inline_tag == "a") {
                if (nd.clean_inline_href.empty()) continue;
                cur_clean_html.append("<a href=\"");
                cur_clean_html.append(escape_html_attr(nd.clean_inline_href));
                cur_clean_html.append("\">");
            } else {
                cur_clean_html.push_back('<');
                cur_clean_html.append(nd.clean_inline_tag);
                cur_clean_html.push_back('>');
            }
            cur_open_inline_tags.push_back(nd.clean_inline_tag);
        }
    }
}

void CherryDomParser::finalize_active_link(std::size_t close_end) {
    if (active_links.empty()) return;
    ActiveCherryLink al = std::move(active_links.back());
    active_links.pop_back();
    if (al.resolved_href.empty()) return;
    HtmlLink lnk;
    lnk.resolved_url = std::move(al.resolved_href);
    lnk.text = normalize_whitespace(al.text_buf, false);
    if (lnk.text.empty() && !al.accessible_label.empty()) {
        lnk.text = normalize_whitespace(decode_html_entities(al.accessible_label), false);
    }
    lnk.rel = std::move(al.rel);
    lnk.raw_byte_offset = al.open_lt;
    lnk.raw_byte_end = close_end;
    lnk.dom_depth = al.dom_depth;
    lnk.parent_node_id = al.parent_node_id;
    lnk.anchor_block_index = al.anchor_item_index;
    lnk.dom_path = std::move(al.dom_path);
    lnk.class_tokens = std::move(al.class_tokens);
    lnk.in_nav_or_aside = al.in_nav_or_aside;
    classify_link_navigation_cues(
        lnk.text, lnk.rel, lnk.is_prev_cue, lnk.is_next_cue, lnk.is_toc_cue, lnk.resolved_url);
    lnk.has_ad_hint = has_image_or_link_ad_hint(al.cls, al.id, lnk.rel, lnk.resolved_url, lnk.text);
    doc.links.push_back(std::move(lnk));
}

}

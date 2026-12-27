#include "sentinel/html/html_cherry_dom.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html_cherry_dom_state.hpp"
#include "html_cherry_internal.hpp"
#include "html_scan_utils.hpp"
#include "html_topology.hpp"
#include "sentinel/html/html_byline.hpp"
#include "sentinel/html/html_features.hpp"
#include "sentinel/html/html_media_links.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace detail {

namespace {

constexpr std::size_t kMaxCherryDomDepth = 512U;

std::uint8_t heading_level_for_tag(HtmlTagKind k) noexcept {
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

std::uint32_t parse_positive_u32(std::string_view raw, std::uint32_t fallback) noexcept {
    const std::string_view t = sentinel::trim_ascii(raw);
    if (t.empty()) return fallback;
    std::uint64_t val = 0ULL;
    bool any = false;
    for (const char ch : t) {
        if (ch < '0' || ch > '9') break;
        any = true;
        val = val * 10ULL + static_cast<std::uint64_t>(ch - '0');
        if (val > 1000000ULL) return 1000000U;
    }
    return any ? static_cast<std::uint32_t>(val) : fallback;
}

bool is_cherry_block_boundary(std::string_view tag) noexcept {
    return is_block_boundary_tag(tag) || tag == "figure" || tag == "figcaption" ||
           tag == "hr" || tag == "details" || tag == "summary" || tag == "dl" ||
           tag == "dt" || tag == "dd" || tag == "tr" || tag == "td" || tag == "th";
}

std::string map_inline_clean_tag(std::string_view tag) {
    if (tag == "strong" || tag == "b") return "strong";
    if (tag == "em" || tag == "i") return "em";
    if (tag == "del" || tag == "s" || tag == "strike") return "del";
    if (tag == "code" || tag == "kbd" || tag == "samp" || tag == "sup" || tag == "sub") {
        return std::string(tag);
    }
    return {};
}

}

CherryDomParser::CherryDomParser(std::string_view html_in, std::string_view source_url_in)
    : html(html_in), source_url(source_url_in), cur_start(html_in.size()) {
    doc.raw_bytes = html.size();
    doc.source_url = std::string(source_url);
    doc.effective_base_url = std::string(source_url);
    stack.reserve(64U);
    list_states.reserve(8U);
    active_links.reserve(4U);
    item_ancestor_paths.reserve(128U);
}

HtmlTagKind CherryDomParser::current_enclosing_tag() const noexcept {
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (it->tag == "dt" || it->tag == "dd" || it->tag == "dl" ||
            it->tag == "details" || it->tag == "summary" ||
            it->tag == "figure" || it->tag == "figcaption") {
            return HtmlTagKind::p;
        }
        if (it->kind != HtmlTagKind::unknown && it->kind != HtmlTagKind::span &&
            it->kind != HtmlTagKind::code) {
            return it->kind;
        }
    }
    return HtmlTagKind::p;
}

bool CherryDomParser::in_heading_now() const noexcept {
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (heading_level_for_tag(it->kind) > 0U) return true;
    }
    return false;
}

bool CherryDomParser::in_list_item_now() const noexcept {
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (it->tag == "li") return true;
        if (it->tag == "ul" || it->tag == "ol" || it->tag == "dl" ||
            it->tag == "details" || it->tag == "blockquote" ||
            it->tag == "figure" || it->is_admonition_quote) {
            return false;
        }
    }
    return false;
}

std::vector<CherryListLevel> CherryDomParser::snapshot_list_stack() const {
    std::vector<CherryListLevel> snap;
    snap.reserve(list_states.size());
    for (const auto& ls : list_states) {
        snap.push_back(CherryListLevel{
            ls.ordered, ls.start, ls.current_ordinal, ls.list_node_id, ls.current_li_node_id});
    }
    return snap;
}

std::string CherryDomParser::build_dom_path(
    std::string_view leaf_tag,
    std::string_view leaf_first_cls) const {
    std::vector<std::string> parts;
    parts.reserve(7U);
    for (const auto& nd : stack) {
        if (nd.tag == "html") continue;
        std::string seg = nd.tag;
        if (!nd.class_tokens.empty()) {
            seg.push_back('.');
            seg.append(nd.class_tokens[0]);
        }
        parts.push_back(std::move(seg));
    }
    if (!leaf_tag.empty()) {
        std::string seg(leaf_tag);
        if (!leaf_first_cls.empty()) {
            seg.push_back('.');
            seg.append(leaf_first_cls);
        }
        parts.push_back(std::move(seg));
    }
    const std::size_t start = (parts.size() > 6U) ? (parts.size() - 6U) : 0U;
    std::string out;
    for (std::size_t i = start; i < parts.size(); ++i) {
        if (i > start) out.append(" > ");
        out.append(parts[i]);
    }
    return out;
}

FragmentContext CherryDomParser::make_frag_context(
    std::string_view leaf_tag,
    std::string_view leaf_cls) const {
    FragmentContext fctx;
    fctx.effective_base_url = doc.effective_base_url;
    fctx.base_depth = static_cast<std::uint16_t>(std::min<std::size_t>(stack.size(), 65535U));
    fctx.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
    fctx.anchor_item_index = static_cast<std::uint32_t>(doc.items.size());
    fctx.dom_path_prefix = build_dom_path(leaf_tag, leaf_cls);
    fctx.in_article = (article_depth > 0);
    fctx.in_main = (main_depth > 0);
    fctx.in_nav_aside = (nav_aside_depth > 0);
    fctx.in_header_footer = (header_footer_depth > 0);
    fctx.in_heading = in_heading_now();
    return fctx;
}

void CherryDomParser::emit_item(EmitItemSpec spec) {
    const std::size_t clamped_start = std::min(spec.raw_start, html.size());
    const std::size_t clamped_end = std::min(std::max(spec.raw_end, clamped_start), html.size());

    CherryCandidateItem item;
    item.item_index = static_cast<std::uint32_t>(doc.items.size());
    item.kind = spec.kind;
    item.tag = spec.tag;
    item.heading_level = (spec.kind == CherryItemKind::heading) ? heading_level_for_tag(spec.tag) : 0U;
    const std::size_t eff_depth = stack.size() + (spec.leaf_tag.empty() ? 0U : 1U);
    item.dom_depth = static_cast<std::uint16_t>(std::min<std::size_t>(eff_depth, 65535U));
    item.raw_byte_offset = clamped_start;
    item.raw_byte_end = clamped_end;
    item.dom_path = build_dom_path(
        spec.leaf_tag,
        spec.leaf_cls.empty() ? std::string_view{} : std::string_view(spec.leaf_cls[0]));
    item.code_language = std::move(spec.code_lang);
    item.caption = std::move(spec.caption);
    if (spec.lstack.empty() && in_list_item_now()) {
        spec.lstack = snapshot_list_stack();
    }
    item.list_stack = std::move(spec.lstack);
    item.container_stack = spec.cstack.empty() ? snapshot_container_stack() : std::move(spec.cstack);
    item.semantic_tag = current_semantic_tag();
    for (const auto& fr : item.container_stack) {
        if (fr.kind == CherryContainerKind::dl) {
            item.dl_node_id = fr.node_id;
            item.dd_node_id = fr.sub_slot_id;
        } else if (fr.kind == CherryContainerKind::details) {
            item.details_node_id = fr.node_id;
        }
    }
    item.has_math = spec.has_math;
    item.has_visual_media = !spec.imgs.empty();
    for (auto& im : spec.imgs) im.anchor_block_index = item.item_index;
    item.images = std::move(spec.imgs);

    std::vector<std::uint32_t> anc_path;
    anc_path.reserve(stack.size() + 2U);
    anc_path.push_back(0U);
    for (const auto& nd : stack) anc_path.push_back(nd.node_id);

    if (!spec.leaf_tag.empty()) {
        const std::uint32_t leaf_id = next_node_id++;
        if (!stack.empty()) {
            item.sibling_index = stack.back().child_item_count++;
            item.parent_tag_hash = hash_tag_name_32(stack.back().tag);
            item.parent_node_id = stack.back().node_id;
        } else {
            item.sibling_index = root_child_items++;
            item.parent_tag_hash = hash_tag_name_32("root");
            item.parent_node_id = 0U;
        }
        anc_path.push_back(leaf_id);
        for (const auto& tok : spec.leaf_cls) {
            if (item.class_tokens.size() < 16U) item.class_tokens.push_back(tok);
        }
    } else if (stack.size() >= 2U) {
        const auto& parent = stack[stack.size() - 2U];
        item.sibling_index = stack[stack.size() - 2U].child_item_count++;
        item.parent_tag_hash = hash_tag_name_32(parent.tag);
        item.parent_node_id = parent.node_id;
    } else {
        item.sibling_index = root_child_items++;
        item.parent_tag_hash = hash_tag_name_32("root");
        item.parent_node_id = 0U;
    }

    for (std::size_t depth_back = 0U;
         depth_back < 3U && depth_back < stack.size() && item.class_tokens.size() < 16U;
         ++depth_back) {
        const auto& nd = stack[stack.size() - 1U - depth_back];
        for (const auto& tok : nd.class_tokens) {
            if (item.class_tokens.size() >= 16U) break;
            if (std::find(item.class_tokens.begin(), item.class_tokens.end(), tok) ==
                item.class_tokens.end()) {
                item.class_tokens.push_back(tok);
            }
        }
    }

    compute_text_stats(
        spec.plain, item.char_count, item.cjk_char_count, item.ascii_word_count, item.punctuation_count);
    compute_extra_lexical_stats(
        spec.plain, item.digit_count, item.uppercase_count, item.newline_count);
    item.link_char_count = std::min(spec.link_chars, item.char_count);
    item.link_text_ratio = (item.char_count > 0U)
        ? static_cast<float>(item.link_char_count) / static_cast<float>(item.char_count)
        : 0.0F;

    item.in_article_tag = (article_depth > 0);
    item.in_main_tag = (main_depth > 0);
    item.in_nav_or_aside = (nav_aside_depth > 0);
    item.in_header_or_footer = (header_footer_depth > 0);
    item.has_boiler_class = (boiler_depth > 0 || spec.leaf_boiler);
    item.has_content_class = (content_depth > 0 || spec.leaf_content) && !item.has_boiler_class;
    item.has_comment_class = (comment_depth > 0 || spec.leaf_comment);
    item.has_date_pattern = has_date_pattern(spec.plain);
    item.has_byline_cue = has_byline_cue(spec.plain);
    item.has_tail_boiler_cue = has_tail_boiler_cue(spec.plain);
    item.plain_text = std::move(spec.plain);
    item.clean_inner_html = std::move(spec.clean_html);

    doc.total_text_chars += item.char_count;
    doc.total_cjk_chars += item.cjk_char_count;
    doc.total_ascii_words += item.ascii_word_count;
    item_ancestor_paths.push_back(std::move(anc_path));
    doc.items.push_back(std::move(item));
}

void CherryDomParser::reset_current_run() noexcept {
    cur_plain.clear();
    cur_clean_html.clear();
    cur_link_text.clear();
    cur_open_inline_tags.clear();
    cur_images.clear();
    cur_list_stack.clear();
    cur_container_stack.clear();
    cur_has_math = false;
    cur_run_started = false;
    cur_start = html.size();
    cur_end = 0U;
}

void CherryDomParser::flush_current(std::size_t fallback_end, bool use_top_span) {
    if (!cur_open_inline_tags.empty()) {
        for (auto it = cur_open_inline_tags.rbegin(); it != cur_open_inline_tags.rend(); ++it) {
            cur_clean_html.append("</");
            cur_clean_html.append(*it);
            cur_clean_html.push_back('>');
        }
        cur_open_inline_tags.clear();
    }

    const std::string clean_plain = normalize_whitespace(cur_plain, false);
    const std::string clean_html_trimmed = std::string(sentinel::trim_ascii(cur_clean_html));
    const bool has_imgs = !cur_images.empty();
    if (clean_plain.empty() && !has_imgs) {
        reset_current_run();
        return;
    }

    std::vector<CherryContainerFrame> cstack =
        !cur_container_stack.empty() ? std::move(cur_container_stack) : snapshot_container_stack();
    HtmlTagKind tag = current_enclosing_tag();
    CherryItemKind kind = CherryItemKind::prose;
    if (clean_plain.empty() && has_imgs) {
        kind = CherryItemKind::figure_or_image;
    } else if (heading_level_for_tag(tag) > 0U) {
        kind = CherryItemKind::heading;
    } else if (in_list_item_now() || tag == HtmlTagKind::li) {
        kind = CherryItemKind::list_item;
        tag = HtmlTagKind::li;
    } else if (tag == HtmlTagKind::blockquote) {
        kind = CherryItemKind::blockquote;
    } else {
        for (auto it = cstack.rbegin(); it != cstack.rend(); ++it) {
            if (it->kind == CherryContainerKind::blockquote) {
                kind = CherryItemKind::blockquote;
                break;
            }
            if (it->kind == CherryContainerKind::ul || it->kind == CherryContainerKind::ol ||
                it->kind == CherryContainerKind::figure) {
                break;
            }
        }
    }

    std::string final_plain = clean_plain;
    if (final_plain.empty() && has_imgs) {
        for (const auto& im : cur_images) {
            if (!im.alt.empty()) {
                final_plain = im.alt;
                break;
            }
        }
    }

    EmitItemSpec spec;
    spec.kind = kind;
    spec.tag = tag;
    spec.plain = std::move(final_plain);
    spec.clean_html = clean_html_trimmed;
    if (!cur_list_stack.empty()) {
        spec.lstack = std::move(cur_list_stack);
    } else if (kind == CherryItemKind::list_item || in_list_item_now()) {
        spec.lstack = snapshot_list_stack();
    }
    spec.cstack = std::move(cstack);
    spec.imgs = std::move(cur_images);
    spec.has_math = cur_has_math;
    spec.raw_start = (use_top_span && !stack.empty())
        ? stack.back().open_lt
        : ((cur_start < html.size()) ? cur_start : fallback_end);
    spec.raw_end = (use_top_span && !stack.empty())
        ? fallback_end
        : ((cur_end > spec.raw_start) ? cur_end : fallback_end);
    spec.link_chars = count_non_ws_codepoints(normalize_whitespace(cur_link_text, false));
    emit_item(std::move(spec));
    reset_current_run();
}

void CherryDomParser::pop_top(std::size_t close_end) {
    if (stack.empty()) return;
    CherryDomNode node = std::move(stack.back());
    stack.pop_back();
    if (!node.clean_inline_tag.empty()) {
        for (std::size_t idx = cur_open_inline_tags.size(); idx > 0U; --idx) {
            if (cur_open_inline_tags[idx - 1U] == node.clean_inline_tag) {
                while (cur_open_inline_tags.size() >= idx) {
                    cur_clean_html.append("</");
                    cur_clean_html.append(cur_open_inline_tags.back());
                    cur_clean_html.push_back('>');
                    cur_open_inline_tags.pop_back();
                }
                break;
            }
        }
    }
    if (node.tag == "article" && article_depth > 0) --article_depth;
    if (node.tag == "main" && main_depth > 0) --main_depth;
    if ((node.tag == "nav" || (node.tag == "aside" && !node.is_admonition_quote)) &&
        nav_aside_depth > 0) {
        --nav_aside_depth;
    }
    if ((node.tag == "header" || node.tag == "footer") && header_footer_depth > 0) --header_footer_depth;
    if (node.boiler_hint && boiler_depth > 0) --boiler_depth;
    if (node.content_hint && content_depth > 0) --content_depth;
    if (node.comment_hint && comment_depth > 0) --comment_depth;
    if (node.opened_link) {
        if (link_depth > 0) --link_depth;
        finalize_active_link(close_end);
    }
    if (node.opened_list && !list_states.empty()) list_states.pop_back();
    if (node.tag == "li" && !list_states.empty() &&
        list_states.back().current_li_node_id == node.node_id) {
        list_states.back().current_li_node_id = 0U;
    }
    if (node.tag == "picture" && picture_depth > 0) {
        --picture_depth;
        if (picture_depth == 0) pending_picture_srcset.clear();
    }
}

void CherryDomParser::append_text(std::string_view seg, std::size_t seg_start, std::size_t seg_end) {
    if (seg.empty()) return;
    const std::string decoded = decode_html_entities(seg);
    if (!cur_run_started) {
        if (sentinel::trim_ascii(decoded).empty()) return;
        begin_current_run(seg_start);
    }
    cur_end = seg_end;
    cur_plain.append(decoded);
    cur_clean_html.append(escape_html_text(decoded));
    if (link_depth > 0) {
        cur_link_text.append(decoded);
        if (!active_links.empty()) active_links.back().text_buf.append(decoded);
    } else if (!cur_link_text.empty() && cur_link_text.back() != ' ') {
        cur_link_text.push_back(' ');
    }
}

CherryDomDocument CherryDomParser::parse() {
    std::size_t pos = 0U;
    while (pos < html.size()) {
        const std::size_t lt = html.find('<', pos);
        const std::size_t text_end = (lt == std::string_view::npos) ? html.size() : lt;
        if (text_end > pos) append_text(html.substr(pos, text_end - pos), pos, text_end);
        if (lt == std::string_view::npos) break;
        if (lt + 1U >= html.size()) {
            append_text("<", lt, lt + 1U);
            break;
        }
        const unsigned char next_ch = static_cast<unsigned char>(html[lt + 1U]);
        if (std::isalpha(next_ch) == 0 && next_ch != '/' && next_ch != '!' && next_ch != '?') {
            append_text("<", lt, lt + 1U);
            pos = lt + 1U;
            continue;
        }
        if (html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = html.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? html.size() : (ec + 3U);
            continue;
        }
        if (lt + 9U <= html.size() && ascii_iequals(html.substr(lt, 9U), "<![cdata[")) {
            const std::size_t ec = html.find("]]>", lt + 9U);
            pos = (ec == std::string_view::npos) ? html.size() : (ec + 3U);
            continue;
        }
        if (next_ch == '!' || next_ch == '?') {
            const std::size_t gt = html.find('>', lt + 2U);
            pos = (gt == std::string_view::npos) ? html.size() : (gt + 1U);
            continue;
        }
        const std::size_t gt = find_tag_end(html, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw_inner = html.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty()) continue;

        if (raw_inner[0] == '/') {
            const std::string_view ci = sentinel::trim_ascii(raw_inner.substr(1U));
            std::size_t ne = 0U;
            while (ne < ci.size() && std::isspace(static_cast<unsigned char>(ci[ne])) == 0 && ci[ne] != '/') ++ne;
            const std::string tag_name = sentinel::to_lower_ascii(ci.substr(0U, ne));
            const bool closing_top = (!stack.empty() && stack.back().tag == tag_name);
            if (is_cherry_block_boundary(tag_name)) flush_current(pos, closing_top);
            for (std::size_t idx = stack.size(); idx > 0U; --idx) {
                if (stack[idx - 1U].tag == tag_name) {
                    while (stack.size() >= idx) pop_top(pos);
                    break;
                }
            }
            continue;
        }

        CherryTagAttrs attrs;
        const CherryStartTag start_tag = parse_cherry_start_tag(raw_inner, &attrs);
        const std::string tag_name = sentinel::to_lower_ascii(start_tag.raw_name);
        if (tag_name.empty()) continue;

        const ForeignNs parent_child_ns = stack.empty() ? ForeignNs::Html : stack.back().child_ns;
        const auto [elem_own_ns, elem_child_ns] =
            resolve_element_namespaces(parent_child_ns, tag_name, attrs.base.encoding);
        const bool in_foreign = (elem_own_ns != ForeignNs::Html);
        const bool self_closing = in_foreign
            ? start_tag.self_closing
            : (is_void_tag(tag_name) ||
               (start_tag.self_closing && !is_non_self_closing_html_tag(tag_name)));

        if (tag_name == "script") {
            ++doc.metadata.script_count;
            if (in_foreign && start_tag.self_closing) continue;
            const std::size_t cp = find_closing_raw_tag(html, pos, "script");
            if (contains_ci(attrs.base.type, "ld+json")) {
                parse_json_ld_metadata(html.substr(pos, cp - pos), doc.metadata);
            } else if (contains_ci(attrs.base.type, "math/tex")) {
                const bool is_disp = contains_ci(attrs.base.type, "display");
                const std::string tex = normalize_whitespace(html.substr(pos, cp - pos), true);
                if (!tex.empty()) {
                    const std::size_t cgt_tmp = (cp < html.size()) ? html.find('>', cp) : std::string_view::npos;
                    const std::size_t end_off = (cgt_tmp == std::string_view::npos) ? html.size() : (cgt_tmp + 1U);
                    if (is_disp) {
                        flush_current(lt, false);
                        EmitItemSpec spec;
                        spec.kind = CherryItemKind::math_block;
                        spec.tag = HtmlTagKind::div;
                        spec.plain = tex;
                        spec.clean_html = escape_html_text(tex);
                        spec.has_math = true;
                        spec.raw_start = lt;
                        spec.raw_end = end_off;
                        spec.leaf_tag = "math";
                        emit_item(std::move(spec));
                    } else {
                        begin_current_run(lt);
                        cur_end = end_off;
                        cur_has_math = true;
                        cur_plain.append(tex);
                        cur_clean_html.append("<span data-sentinel-math=\"inline\">");
                        cur_clean_html.append(escape_html_text(tex));
                        cur_clean_html.append("</span>");
                    }
                }
            }
            const std::size_t cgt = (cp < html.size()) ? html.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? html.size() : (cgt + 1U);
            continue;
        }
        if (tag_name == "style" || (!in_foreign && (tag_name == "title" || tag_name == "textarea"))) {
            if (in_foreign && start_tag.self_closing) continue;
            const std::size_t cp = find_closing_raw_tag(html, pos, tag_name);
            if (!in_foreign && tag_name == "title" && doc.metadata.title.empty() && cp > pos) {
                doc.metadata.title = normalize_whitespace(
                    decode_html_entities(html.substr(pos, cp - pos)), false);
            }
            const std::size_t cgt = (cp < html.size()) ? html.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? html.size() : (cgt + 1U);
            continue;
        }
        if (is_cherry_dropped_subtree_tag(tag_name)) {
            if (!self_closing) pos = skip_nested_element(html, pos, tag_name);
            continue;
        }
        if (tag_name == "iframe") {
            if (is_element_hidden(tag_name, attrs, article_depth > 0 || main_depth > 0, false)) {
                if (!self_closing) pos = skip_nested_element(html, pos, tag_name);
            } else {
                handle_iframe(attrs, lt, pos, self_closing);
            }
            continue;
        }
        if (tag_name == "base" && !attrs.base.href.empty() && doc.metadata.base_href.empty()) {
            const std::string resolved_base = resolve_html_url(source_url, attrs.base.href);
            if (!resolved_base.empty()) {
                doc.metadata.base_href =
                    std::string(sentinel::trim_ascii(decode_html_entities(attrs.base.href)));
                doc.effective_base_url = resolved_base;
            }
            continue;
        }
        if (tag_name == "meta") {
            handle_head_meta(attrs);
            continue;
        }
        if (tag_name == "link") {
            handle_head_link(attrs, lt, pos);
            continue;
        }
        if (is_math_container_tag(tag_name, attrs.base.cls)) {
            if (is_math_element_hidden(attrs)) {
                if (!self_closing) pos = skip_nested_element(html, pos, tag_name);
            } else {
                handle_math_container(tag_name, attrs, lt, pos, self_closing);
            }
            continue;
        }

        const bool is_media_tag = (tag_name == "img" || tag_name == "picture" || tag_name == "figure");
        if (is_element_hidden(tag_name, attrs, article_depth > 0 || main_depth > 0, is_media_tag)) {
            if (!self_closing) {
                const std::size_t close_end = skip_nested_element(html, pos, tag_name);
                const bool only_font_zero =
                    !attrs.has_hidden && !ascii_iequals(sentinel::trim_ascii(attrs.aria_hidden), "true") &&
                    tag_name != "dialog" && !ascii_iequals(sentinel::trim_ascii(attrs.aria_modal), "true") &&
                    !ascii_iequals(sentinel::trim_ascii(attrs.base.role), "dialog") &&
                    !is_inline_style_hidden(attrs.style, true) && is_inline_style_hidden(attrs.style, false);
                if (!only_font_zero || !fragment_contains_media_tag(html.substr(pos, close_end - pos))) {
                    pos = close_end;
                    continue;
                }
            } else {
                continue;
            }
        }

        if (tag_name == "time" && !attrs.base.datetime.empty() &&
            (doc.metadata.published_at.empty() ||
             (doc.metadata.published_at_from_json_ld && !doc.metadata.json_ld_published_at_from_article))) {
            doc.metadata.published_at =
                normalize_whitespace(decode_html_entities(attrs.base.datetime), false);
            doc.metadata.published_at_from_json_ld = false;
        }
        if (tag_name == "form") ++doc.metadata.form_count;
        if (tag_name == "nav") ++doc.metadata.nav_count;
        if (matches_price_hint(attrs.base.cls) || matches_price_hint(attrs.base.id) ||
            ascii_iequals(attrs.base.itemprop, "price")) {
            ++doc.metadata.price_marker_count;
        }
        if (matches_cart_hint(attrs.base.cls) || matches_cart_hint(attrs.base.id)) {
            ++doc.metadata.add_to_cart_marker_count;
        }

        if (tag_name == "hr") {
            flush_current(lt, false);
            EmitItemSpec spec;
            spec.kind = CherryItemKind::horizontal_rule;
            spec.tag = HtmlTagKind::unknown;
            spec.raw_start = lt;
            spec.raw_end = pos;
            spec.leaf_tag = "hr";
            spec.leaf_cls = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
            emit_item(std::move(spec));
            continue;
        }
        if (tag_name == "br") {
            std::size_t look = pos;
            while (look < html.size() && std::isspace(static_cast<unsigned char>(html[look])) != 0) ++look;
            const bool double_br =
                look + 3U <= html.size() && html[look] == '<' &&
                ascii_iequals(html.substr(look + 1U, 2U), "br") &&
                (look + 3U == html.size() || html[look + 3U] == '>' || html[look + 3U] == '/' ||
                 std::isspace(static_cast<unsigned char>(html[look + 3U])) != 0);
            if (double_br) {
                flush_current(lt, false);
                const std::size_t gt2 = find_tag_end(html, look + 1U);
                if (gt2 != std::string_view::npos) pos = gt2 + 1U;
            } else if (!cur_plain.empty() || !cur_clean_html.empty()) {
                cur_clean_html.append("<br>");
                cur_plain.push_back('\n');
            }
            continue;
        }
        if (tag_name == "source" && picture_depth > 0 && pending_picture_srcset.empty()) {
            const std::string_view cand =
                !attrs.base.data_srcset.empty() ? attrs.base.data_srcset : attrs.base.srcset;
            if (!cand.empty()) pending_picture_srcset = std::string(cand);
            continue;
        }
        if (tag_name == "img") {
            handle_img(attrs, lt, pos);
            continue;
        }
        if (tag_name == "figure" && !self_closing && handle_figure(attrs, lt, pos)) continue;
        if (tag_name == "pre" && !self_closing) {
            handle_pre(attrs, lt, pos);
            continue;
        }
        if (tag_name == "table" && !self_closing && handle_table(attrs, lt, pos)) continue;
        bool admonition_quote = false;
        if (!self_closing &&
            is_admonition_callout_candidate(tag_name, attrs.base.cls, attrs.base.id)) {
            const std::size_t qend = skip_nested_element(html, pos, tag_name);
            const std::size_t qinner_end = find_inner_end_before_close(html, pos, qend);
            admonition_quote = !fragment_contains_layout_wrapper_tag(
                html.substr(pos, qinner_end - pos), article_depth > 0 || main_depth > 0);
        }
        const bool demo_by_class =
            !self_closing && (tag_name == "div" || tag_name == "section") &&
            has_demo_box_class(attrs.base.cls, attrs.base.id);
        const bool demo_by_style =
            !self_closing && (tag_name == "div" || tag_name == "section") &&
            has_inline_grid_or_flex_display(attrs.style);
        if ((demo_by_class || demo_by_style) &&
            handle_demo_box(tag_name, attrs, lt, pos, demo_by_class)) {
            continue;
        }

        if (tag_name == "a" && !self_closing && in_heading_now()) {
            const std::size_t close_end = skip_nested_element(html, pos, "a");
            const std::size_t inner_end = find_inner_end_before_close(html, pos, close_end);
            const std::string_view ainner = html.substr(pos, inner_end - pos);
            const std::string_view raw_href = sentinel::trim_ascii(attrs.base.href);
            auto fctx = make_frag_context("a", {});
            fctx.in_heading = false;
            const SanitizedFragmentResult ares = sanitize_html_fragment(ainner, pos, fctx);
            if ((raw_href.empty() || raw_href.front() == '#') &&
                is_permalink_only_text(ares.plain_text) && ares.images.empty()) {
                pos = close_end;
                continue;
            }
        }

        if (is_cherry_block_boundary(tag_name)) flush_current(lt, false);
        if (tag_name == "li") {
            for (std::size_t idx = stack.size(); idx > 0U; --idx) {
                if (stack[idx - 1U].tag == "ul" || stack[idx - 1U].tag == "ol") break;
                if (stack[idx - 1U].tag == "li") {
                    while (stack.size() >= idx) pop_top(lt);
                    break;
                }
            }
        } else if (tag_name == "dt" || tag_name == "dd") {
            for (std::size_t idx = stack.size(); idx > 0U; --idx) {
                if (stack[idx - 1U].tag == "dl") break;
                if (stack[idx - 1U].tag == "dt" || stack[idx - 1U].tag == "dd") {
                    while (stack.size() >= idx) pop_top(lt);
                    break;
                }
            }
        }
        if (tag_name == "li" && !list_states.empty()) {
            auto& top_ls = list_states.back();
            if (!attrs.value.empty()) {
                const std::uint32_t v = parse_positive_u32(attrs.value, top_ls.next_ordinal);
                top_ls.current_ordinal = v;
                top_ls.next_ordinal = v + 1U;
            } else {
                top_ls.current_ordinal = top_ls.next_ordinal++;
            }
        }

        if (!self_closing && stack.size() < kMaxCherryDomDepth) {
            CherryDomNode node;
            node.node_id = next_node_id++;
            node.tag = tag_name;
            node.kind = classify_tag(tag_name);
            node.child_ns = elem_child_ns;
            node.open_lt = lt;
            node.boiler_hint = matches_boiler_hint(attrs.base.cls) || matches_boiler_hint(attrs.base.id);
            node.content_hint = !node.boiler_hint &&
                (matches_content_hint(attrs.base.cls) || matches_content_hint(attrs.base.id));
            node.comment_hint = has_comment_class_hint(attrs.base.cls, attrs.base.id);
            node.class_tokens = tokenize_class_and_id(attrs.base.cls, attrs.base.id);
            node.raw_cls = std::string(attrs.base.cls);
            node.is_admonition_quote = admonition_quote;

            if (tag_name == "article") ++article_depth;
            if (tag_name == "main") ++main_depth;
            if (tag_name == "nav" || (tag_name == "aside" && !node.is_admonition_quote)) ++nav_aside_depth;
            if (tag_name == "header" || tag_name == "footer") ++header_footer_depth;
            if (node.boiler_hint) ++boiler_depth;
            if (node.content_hint) ++content_depth;
            if (node.comment_hint) ++comment_depth;

            if (tag_name == "li" && !list_states.empty()) {
                list_states.back().current_li_node_id = node.node_id;
            } else if (tag_name == "ul") {
                list_states.push_back(ActiveListState{false, 1U, 1U, 1U, node.node_id, 0U});
                node.opened_list = true;
            } else if (tag_name == "ol") {
                const std::uint32_t st_num = parse_positive_u32(attrs.start, 1U);
                list_states.push_back(ActiveListState{true, st_num, st_num, st_num, node.node_id, 0U});
                node.opened_list = true;
            } else if (tag_name == "picture") {
                ++picture_depth;
                pending_picture_srcset.clear();
            } else if (tag_name == "a") {
                const std::string safe_href =
                    sanitize_html_url(attrs.base.href, doc.effective_base_url, true);
                node.opened_link = true;
                ++link_depth;
                ActiveCherryLink al;
                al.open_lt = lt;
                al.resolved_href = safe_href;
                al.rel = std::string(attrs.base.rel);
                al.cls = std::string(attrs.base.cls);
                al.id = std::string(attrs.base.id);
                al.accessible_label = !attrs.base.aria_label.empty()
                    ? std::string(attrs.base.aria_label)
                    : std::string(attrs.base.title_attr);
                al.dom_depth = static_cast<std::uint16_t>(std::min<std::size_t>(stack.size() + 1U, 65535U));
                al.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
                al.anchor_item_index = static_cast<std::uint32_t>(doc.items.size());
                al.dom_path = build_dom_path(
                    "a", node.class_tokens.empty() ? std::string_view{} : std::string_view(node.class_tokens[0]));
                al.class_tokens = node.class_tokens;
                al.in_nav_or_aside = (nav_aside_depth > 0);
                active_links.push_back(std::move(al));
                if (!safe_href.empty()) {
                    node.clean_inline_tag = "a";
                    node.clean_inline_href = safe_href;
                    if (cur_run_started) {
                        cur_clean_html.append("<a href=\"");
                        cur_clean_html.append(escape_html_attr(safe_href));
                        cur_clean_html.append("\">");
                        cur_open_inline_tags.push_back("a");
                    }
                }
            } else {
                const std::string canon = map_inline_clean_tag(tag_name);
                if (!canon.empty()) {
                    node.clean_inline_tag = canon;
                    if (cur_run_started) {
                        cur_clean_html.push_back('<');
                        cur_clean_html.append(canon);
                        cur_clean_html.push_back('>');
                        cur_open_inline_tags.push_back(canon);
                    }
                }
            }
            stack.push_back(std::move(node));
        }
    }

    flush_current(html.size(), false);
    while (!stack.empty()) pop_top(html.size());
    finalize_document();
    return std::move(doc);
}

}

CherryDomDocument parse_cherry_dom_tree(std::string_view html, std::string_view source_url) {
    detail::CherryDomParser parser(html, source_url);
    return parser.parse();
}

}

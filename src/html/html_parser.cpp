#include "sentinel/html/html_parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "html_scan_utils.hpp"
#include "html_topology.hpp"
#include "sentinel/html/html_byline.hpp"
#include "sentinel/html/html_features.hpp"
#include "sentinel/html/html_media_links.hpp"
#include "sentinel/html/html_table_code.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

constexpr std::size_t kMaxDomDepth = 512U;

using detail::ParsedAttrs;
using detail::ParsedStartTag;
using detail::parse_start_tag;

struct DomNode {
    std::uint32_t node_id{0U};
    std::string tag{};
    HtmlTagKind kind{HtmlTagKind::unknown};
    detail::ForeignNs child_ns{detail::ForeignNs::Html};
    std::size_t open_lt{0U};
    bool boiler_hint{false};
    bool content_hint{false};
    bool emitted_child_block{false};
    std::uint32_t child_block_count{0U};
    std::vector<std::string> class_tokens{};
    std::string raw_cls{};
};

struct ActiveLink {
    std::size_t open_lt{0U};
    std::string href{};
    std::string rel{};
    std::string cls{};
    std::string id{};
    std::string accessible_label{};
    std::uint16_t dom_depth{0U};
    std::uint32_t parent_node_id{0U};
    std::uint32_t anchor_block_index{0U};
    std::string dom_path{};
    std::vector<std::string> class_tokens{};
    bool in_nav_or_aside{false};
    std::string text_buf{};
};

std::string build_dom_path(
    const std::vector<DomNode>& stack,
    std::string_view leaf_tag = {},
    std::string_view leaf_first_cls = {}) {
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

}

std::string_view tag_kind_name(HtmlTagKind kind) noexcept {
    switch (kind) {
        case HtmlTagKind::h1: return "h1";
        case HtmlTagKind::h2: return "h2";
        case HtmlTagKind::h3: return "h3";
        case HtmlTagKind::h4: return "h4";
        case HtmlTagKind::h5: return "h5";
        case HtmlTagKind::h6: return "h6";
        case HtmlTagKind::p: return "p";
        case HtmlTagKind::article: return "article";
        case HtmlTagKind::section: return "section";
        case HtmlTagKind::li: return "li";
        case HtmlTagKind::pre: return "pre";
        case HtmlTagKind::code: return "code";
        case HtmlTagKind::blockquote: return "blockquote";
        case HtmlTagKind::table: return "table";
        case HtmlTagKind::td: return "td";
        case HtmlTagKind::th: return "th";
        case HtmlTagKind::div: return "div";
        case HtmlTagKind::span: return "span";
        default: return "unknown";
    }
}

ParsedHtmlDocument parse_html_document(std::string_view html, std::string_view source_url) {
    ParsedHtmlDocument doc;
    doc.raw_bytes = html.size();
    doc.source_url = std::string(source_url);
    doc.effective_base_url = std::string(source_url);

    std::vector<DomNode> stack;
    stack.reserve(64U);
    std::vector<ActiveLink> active_links;
    active_links.reserve(4U);
    std::vector<std::vector<std::uint32_t>> block_ancestor_paths;
    block_ancestor_paths.reserve(128U);
    std::uint32_t next_node_id = 1U;

    int article_depth = 0;
    int main_depth = 0;
    int nav_aside_depth = 0;
    int header_footer_depth = 0;
    int link_depth = 0;
    int boiler_depth = 0;
    int content_depth = 0;
    int inline_code_depth = 0;
    int picture_depth = 0;
    std::uint32_t root_child_blocks = 0U;

    std::string current_text;
    std::string current_link_text;
    std::string inline_code_buf;
    std::string pending_picture_srcset;
    std::size_t current_text_start = html.size();
    std::size_t current_text_end = 0U;

    auto current_block_tag = [&]() -> HtmlTagKind {
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            if (it->kind != HtmlTagKind::unknown && it->kind != HtmlTagKind::span &&
                it->kind != HtmlTagKind::code) {
                return it->kind;
            }
        }
        if (!stack.empty() && stack.back().kind != HtmlTagKind::unknown) return stack.back().kind;
        return HtmlTagKind::p;
    };

    auto flush_inline_code = [&]() {
        if (inline_code_buf.empty()) return;
        const std::string clean_code = detail::normalize_whitespace(inline_code_buf, false);
        inline_code_buf.clear();
        if (!clean_code.empty()) current_text.append(format_inline_code_span(clean_code));
    };

    auto emit_prebuilt_block = [&](
        HtmlTagKind kind,
        std::string clean,
        std::string code_lang,
        std::size_t raw_start,
        std::size_t raw_end,
        std::size_t raw_link_chars,
        std::string_view leaf_tag,
        const std::vector<std::string>& leaf_cls,
        bool leaf_boiler,
        bool leaf_content) {
        if (clean.empty()) return;
        if (detail::contains_ci(clean, "add to cart") || detail::contains_ci(clean, "buy now") ||
            clean.find("\xE5\x8A\xA0\xE5\x85\xA5\xE8\xB4\xAD\xE7\x89\xA9\xE8\xBD\xA6") != std::string::npos ||
            clean.find("\xE7\xAB\x8B\xE5\x8D\xB3\xE8\xB4\xAD\xE4\xB9\xB0") != std::string::npos) {
            ++doc.metadata.add_to_cart_marker_count;
        }
        if (clean.find('$') != std::string::npos || clean.find("\xC2\xA5") != std::string::npos ||
            clean.find("\xEF\xBF\xA5") != std::string::npos || clean.find("\xE2\x82\xAC") != std::string::npos) {
            ++doc.metadata.price_marker_count;
        }

        const std::size_t clamped_start = std::min(raw_start, html.size());
        const std::size_t clamped_end = std::min(std::max(raw_end, clamped_start), html.size());

        HtmlBlock blk;
        blk.tag = kind;
        const std::size_t eff_depth = stack.size() + (leaf_tag.empty() ? 0U : 1U);
        blk.dom_depth = static_cast<std::uint16_t>(std::min<std::size_t>(eff_depth, 65535U));
        blk.block_index = static_cast<std::uint32_t>(doc.blocks.size());
        blk.code_language = std::move(code_lang);
        blk.raw_byte_offset = clamped_start;
        blk.raw_byte_end = clamped_end;
        blk.dom_path = build_dom_path(
            stack,
            leaf_tag,
            leaf_cls.empty() ? std::string_view{} : std::string_view(leaf_cls[0]));

        std::vector<std::uint32_t> anc_path;
        anc_path.reserve(stack.size() + 2U);
        anc_path.push_back(0U);
        for (const auto& nd : stack) {
            anc_path.push_back(nd.node_id);
        }
        if (!leaf_tag.empty()) {
            const std::uint32_t leaf_id = next_node_id++;
            if (!stack.empty()) {
                blk.sibling_index = stack.back().child_block_count++;
                blk.parent_tag_hash = hash_tag_name_32(stack.back().tag);
                blk.parent_node_id = stack.back().node_id;
                stack.back().emitted_child_block = true;
            } else {
                blk.sibling_index = root_child_blocks++;
                blk.parent_tag_hash = hash_tag_name_32("root");
                blk.parent_node_id = 0U;
            }
            anc_path.push_back(leaf_id);
            for (const auto& tok : leaf_cls) {
                if (blk.class_tokens.size() < 16U) blk.class_tokens.push_back(tok);
            }
        } else if (stack.size() >= 2U) {
            const auto& parent = stack[stack.size() - 2U];
            blk.sibling_index = stack[stack.size() - 2U].child_block_count++;
            blk.parent_tag_hash = hash_tag_name_32(parent.tag);
            blk.parent_node_id = parent.node_id;
        } else {
            blk.sibling_index = root_child_blocks++;
            blk.parent_tag_hash = hash_tag_name_32("root");
            blk.parent_node_id = 0U;
        }

        for (std::size_t depth_back = 0U;
             depth_back < 3U && depth_back < stack.size() && blk.class_tokens.size() < 16U;
             ++depth_back) {
            const auto& nd = stack[stack.size() - 1U - depth_back];
            for (const auto& tok : nd.class_tokens) {
                if (blk.class_tokens.size() >= 16U) break;
                if (std::find(blk.class_tokens.begin(), blk.class_tokens.end(), tok) == blk.class_tokens.end()) {
                    blk.class_tokens.push_back(tok);
                }
            }
        }

        blk.byte_len = clean.size();
        detail::compute_text_stats(clean, blk.char_count, blk.cjk_char_count, blk.ascii_word_count, blk.punctuation_count);
        detail::compute_extra_lexical_stats(clean, blk.digit_count, blk.uppercase_count, blk.newline_count);
        blk.link_char_count = std::min(raw_link_chars, blk.char_count);
        blk.link_text_ratio = (blk.char_count > 0U)
            ? static_cast<float>(blk.link_char_count) / static_cast<float>(blk.char_count)
            : 0.0F;
        blk.in_article_tag = (article_depth > 0);
        blk.in_main_tag = (main_depth > 0);
        blk.in_nav_or_aside = (nav_aside_depth > 0);
        blk.in_header_or_footer = (header_footer_depth > 0);
        blk.has_boiler_class = (boiler_depth > 0) || leaf_boiler;
        blk.has_content_class = (content_depth > 0) || leaf_content;
        blk.has_date_pattern = has_date_pattern(clean);
        blk.has_byline_cue = has_byline_cue(clean);
        blk.has_tail_boiler_cue = has_tail_boiler_cue(clean);
        blk.text = std::move(clean);

        doc.total_text_chars += blk.char_count;
        doc.total_cjk_chars += blk.cjk_char_count;
        doc.total_ascii_words += blk.ascii_word_count;
        block_ancestor_paths.push_back(std::move(anc_path));
        doc.blocks.push_back(std::move(blk));
    };

    auto flush_block = [&](std::size_t flush_pos, bool closing_top) {
        flush_inline_code();
        if (current_text.empty()) {
            current_link_text.clear();
            current_text_start = html.size();
            current_text_end = 0U;
            return;
        }
        const HtmlTagKind kind = current_block_tag();
        std::string clean = detail::normalize_whitespace(current_text, false);
        current_text.clear();
        const std::size_t raw_link_chars =
            current_link_text.empty() ? 0U : detail::count_non_ws_codepoints(current_link_text);
        current_link_text.clear();

        std::size_t b_start = current_text_start;
        std::size_t b_end = current_text_end;
        current_text_start = html.size();
        current_text_end = 0U;
        if (clean.empty()) return;

        if (closing_top && !stack.empty() && !stack.back().emitted_child_block &&
            stack.back().open_lt <= flush_pos) {
            b_start = stack.back().open_lt;
            b_end = flush_pos;
            if (stack.size() >= 2U) stack[stack.size() - 2U].emitted_child_block = true;
        } else if (!stack.empty()) {
            stack.back().emitted_child_block = true;
        }
        emit_prebuilt_block(kind, std::move(clean), {}, b_start, b_end, raw_link_chars, {}, {}, false, false);
    };

    auto finalize_link = [&](std::size_t close_end) {
        if (active_links.empty()) return;
        ActiveLink al = std::move(active_links.back());
        active_links.pop_back();
        const std::string resolved = resolve_html_url(doc.effective_base_url, al.href);
        if (resolved.empty()) return;
        HtmlLink lnk;
        lnk.resolved_url = resolved;
        lnk.text = detail::normalize_whitespace(al.text_buf, false);
        if (lnk.text.empty() && !al.accessible_label.empty()) {
            lnk.text = detail::normalize_whitespace(decode_html_entities(al.accessible_label), false);
        }
        lnk.rel = std::move(al.rel);
        lnk.raw_byte_offset = std::min(al.open_lt, html.size());
        lnk.raw_byte_end = std::min(std::max(close_end, lnk.raw_byte_offset), html.size());
        lnk.dom_depth = al.dom_depth;
        lnk.parent_node_id = al.parent_node_id;
        lnk.anchor_block_index = al.anchor_block_index;
        lnk.dom_path = std::move(al.dom_path);
        lnk.class_tokens = std::move(al.class_tokens);
        lnk.in_nav_or_aside = al.in_nav_or_aside;
        classify_link_navigation_cues(
            lnk.text, lnk.rel, lnk.is_prev_cue, lnk.is_next_cue, lnk.is_toc_cue, lnk.resolved_url);
        lnk.has_ad_hint = has_image_or_link_ad_hint(al.cls, al.id, lnk.rel, lnk.resolved_url, lnk.text);
        doc.links.push_back(std::move(lnk));
    };

    auto scan_table_media_and_links = [&](
        std::size_t scan_start,
        std::size_t scan_end,
        const std::vector<std::string>& table_cls_toks) {
        std::vector<ActiveLink> tbl_links;
        int tbl_picture_depth = 0;
        std::string tbl_pic_srcset;
        const std::string table_path_prefix = build_dom_path(
            stack,
            "table",
            table_cls_toks.empty() ? std::string_view{} : std::string_view(table_cls_toks[0]));
        auto append_path_leaf = [&](std::string_view leaf_tag, std::string_view leaf_cls) {
            std::string seg(leaf_tag);
            if (!leaf_cls.empty()) {
                seg.push_back('.');
                seg.append(leaf_cls);
            }
            if (table_path_prefix.empty()) return seg;
            return table_path_prefix + " > " + seg;
        };
        auto finish_tbl_link = [&](std::size_t close_end) {
            if (tbl_links.empty()) return;
            ActiveLink al = std::move(tbl_links.back());
            tbl_links.pop_back();
            const std::string resolved = resolve_html_url(doc.effective_base_url, al.href);
            if (resolved.empty()) return;
            HtmlLink lnk;
            lnk.resolved_url = resolved;
            lnk.text = detail::normalize_whitespace(al.text_buf, false);
            if (lnk.text.empty() && !al.accessible_label.empty()) {
                lnk.text = detail::normalize_whitespace(decode_html_entities(al.accessible_label), false);
            }
            lnk.rel = std::move(al.rel);
            lnk.raw_byte_offset = std::min(al.open_lt, html.size());
            lnk.raw_byte_end = std::min(std::max(close_end, lnk.raw_byte_offset), html.size());
            lnk.dom_depth = al.dom_depth;
            lnk.parent_node_id = al.parent_node_id;
            lnk.anchor_block_index = al.anchor_block_index;
            lnk.dom_path = std::move(al.dom_path);
            lnk.class_tokens = std::move(al.class_tokens);
            lnk.in_nav_or_aside = al.in_nav_or_aside;
            classify_link_navigation_cues(
                lnk.text, lnk.rel, lnk.is_prev_cue, lnk.is_next_cue, lnk.is_toc_cue, lnk.resolved_url);
            lnk.has_ad_hint = has_image_or_link_ad_hint(al.cls, al.id, lnk.rel, lnk.resolved_url, lnk.text);
            doc.links.push_back(std::move(lnk));
        };

        std::size_t sp = scan_start;
        const std::size_t clamped_end = std::min(scan_end, html.size());
        while (sp < clamped_end) {
            const std::size_t ilt = html.find('<', sp);
            const std::size_t seg_end = (ilt == std::string_view::npos || ilt > clamped_end) ? clamped_end : ilt;
            if (seg_end > sp && !tbl_links.empty()) {
                tbl_links.back().text_buf.append(decode_html_entities(html.substr(sp, seg_end - sp)));
            }
            if (ilt == std::string_view::npos || ilt >= clamped_end || ilt + 1U >= clamped_end) break;
            if (html.substr(ilt, 4U) == "<!--") {
                const std::size_t ec = html.find("-->", ilt + 4U);
                sp = (ec == std::string_view::npos) ? clamped_end : std::min(ec + 3U, clamped_end);
                continue;
            }
            if (ilt + 9U <= clamped_end && detail::ascii_iequals(html.substr(ilt, 9U), "<![cdata[")) {
                const std::size_t ec = html.find("]]>", ilt + 9U);
                sp = (ec == std::string_view::npos) ? clamped_end : std::min(ec + 3U, clamped_end);
                continue;
            }
            const unsigned char inch = static_cast<unsigned char>(html[ilt + 1U]);
            if (std::isalpha(inch) == 0 && inch != '/' && inch != '!' && inch != '?') {
                if (!tbl_links.empty()) tbl_links.back().text_buf.push_back('<');
                sp = ilt + 1U;
                continue;
            }
            if (inch == '!' || inch == '?') {
                const std::size_t igt = html.find('>', ilt + 2U);
                sp = (igt == std::string_view::npos) ? clamped_end : std::min(igt + 1U, clamped_end);
                continue;
            }
            const std::size_t igt = detail::find_tag_end(html, ilt + 1U);
            if (igt == std::string_view::npos || igt >= clamped_end) break;
            const std::string_view iraw = html.substr(ilt + 1U, igt - ilt - 1U);
            sp = igt + 1U;
            if (iraw.empty()) continue;
            if (iraw[0] == '/') {
                const std::string_view ci = sentinel::trim_ascii(iraw.substr(1U));
                std::size_t ne = 0U;
                while (ne < ci.size() &&
                       std::isspace(static_cast<unsigned char>(ci[ne])) == 0 &&
                       ci[ne] != '/') {
                    ++ne;
                }
                const std::string tname = sentinel::to_lower_ascii(ci.substr(0U, ne));
                if (tname == "a") {
                    finish_tbl_link(sp);
                } else if (tname == "picture" && tbl_picture_depth > 0) {
                    --tbl_picture_depth;
                    if (tbl_picture_depth == 0) tbl_pic_srcset.clear();
                }
                continue;
            }
            ParsedAttrs iattrs;
            const ParsedStartTag ist = parse_start_tag(iraw, &iattrs);
            const std::string tname = sentinel::to_lower_ascii(ist.raw_name);
            const bool isc = detail::is_void_tag(tname) ||
                             (ist.self_closing && !detail::is_non_self_closing_html_tag(tname));
            if (tname == "script" || tname == "style" || tname == "textarea" || tname == "title") {
                const std::size_t cp = detail::find_closing_raw_tag(html, sp, tname);
                const std::size_t cgt = (cp < clamped_end) ? html.find('>', cp) : std::string_view::npos;
                sp = (cgt == std::string_view::npos) ? clamped_end : std::min(cgt + 1U, clamped_end);
                continue;
            }
            if (!isc && detail::is_nestable_noise_tag(tname)) {
                sp = std::min(detail::skip_nested_element(html, sp, tname), clamped_end);
                continue;
            }
            if (tname == "picture" && !isc) {
                ++tbl_picture_depth;
                tbl_pic_srcset.clear();
            } else if (tname == "source" && tbl_picture_depth > 0 && tbl_pic_srcset.empty()) {
                const std::string_view cand = !iattrs.data_srcset.empty() ? iattrs.data_srcset : iattrs.srcset;
                if (!cand.empty()) tbl_pic_srcset = std::string(cand);
            } else if (tname == "img") {
                RawImgAttrs rimg{
                    iattrs.src, iattrs.srcset, iattrs.data_original, iattrs.data_lazy_src,
                    iattrs.data_src, iattrs.data_actualsrc, iattrs.data_echo, iattrs.data_url,
                    iattrs.data_lazyload, iattrs.data_srcset, tbl_pic_srcset,
                    iattrs.alt, iattrs.width, iattrs.height, iattrs.cls, iattrs.id};
                const auto icls = detail::tokenize_class_and_id(iattrs.cls, iattrs.id);
                auto built_img = build_html_image(
                    rimg,
                    doc.effective_base_url,
                    ilt,
                    sp,
                    static_cast<std::uint16_t>(std::min<std::size_t>(stack.size() + 2U, 65535U)),
                    append_path_leaf("img", icls.empty() ? std::string_view{} : std::string_view(icls[0])),
                    article_depth > 0,
                    main_depth > 0,
                    nav_aside_depth > 0,
                    header_footer_depth > 0);
                built_img.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
                built_img.anchor_block_index = static_cast<std::uint32_t>(doc.blocks.empty() ? 0U : doc.blocks.size() - 1U);
                built_img.class_tokens = icls;
                built_img.is_data_uri = detail::contains_ci(iattrs.src, "data:");
                doc.images.push_back(std::move(built_img));
            } else if (tname == "a") {
                const auto icls = detail::tokenize_class_and_id(iattrs.cls, iattrs.id);
                ActiveLink al;
                al.open_lt = ilt;
                al.href = std::string(iattrs.href);
                al.rel = std::string(iattrs.rel);
                al.cls = std::string(iattrs.cls);
                al.id = std::string(iattrs.id);
                al.accessible_label = !iattrs.aria_label.empty()
                    ? std::string(iattrs.aria_label)
                    : std::string(iattrs.title_attr);
                al.dom_depth = static_cast<std::uint16_t>(std::min<std::size_t>(stack.size() + 2U, 65535U));
                al.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
                al.anchor_block_index = static_cast<std::uint32_t>(doc.blocks.empty() ? 0U : doc.blocks.size() - 1U);
                al.dom_path = append_path_leaf("a", icls.empty() ? std::string_view{} : std::string_view(icls[0]));
                al.class_tokens = icls;
                al.in_nav_or_aside = (nav_aside_depth > 0);
                tbl_links.push_back(std::move(al));
                if (isc) finish_tbl_link(sp);
            }
        }
        while (!tbl_links.empty()) finish_tbl_link(clamped_end);
    };

    auto pop_top = [&](std::size_t close_end) {
        if (stack.empty()) return;
        const DomNode node = std::move(stack.back());
        stack.pop_back();
        if (node.emitted_child_block && !stack.empty()) stack.back().emitted_child_block = true;
        if (node.tag == "article" && article_depth > 0) --article_depth;
        if (node.tag == "main" && main_depth > 0) --main_depth;
        if ((node.tag == "nav" || node.tag == "aside") && nav_aside_depth > 0) --nav_aside_depth;
        if ((node.tag == "header" || node.tag == "footer") && header_footer_depth > 0) --header_footer_depth;
        if (node.tag == "a") {
            if (link_depth > 0) --link_depth;
            finalize_link(close_end);
        }
        if (node.tag == "code" && inline_code_depth > 0) {
            --inline_code_depth;
            if (inline_code_depth == 0) flush_inline_code();
        }
        if (node.tag == "picture" && picture_depth > 0) {
            --picture_depth;
            if (picture_depth == 0) pending_picture_srcset.clear();
        }
        if (node.boiler_hint && boiler_depth > 0) --boiler_depth;
        if (node.content_hint && content_depth > 0) --content_depth;
    };

    auto append_text_segment = [&](std::string_view seg, std::size_t seg_start, std::size_t seg_end) {
        if (seg.empty()) return;
        const std::string decoded = decode_html_entities(seg);
        if (current_text.empty() && inline_code_buf.empty()) current_text_start = seg_start;
        current_text_end = seg_end;
        if (inline_code_depth > 0) inline_code_buf.append(decoded);
        else current_text.append(decoded);
        if (link_depth > 0) {
            current_link_text.append(decoded);
            if (!active_links.empty()) active_links.back().text_buf.append(decoded);
        } else if (!current_link_text.empty() && current_link_text.back() != ' ') {
            current_link_text.push_back(' ');
        }
    };

    std::size_t pos = 0U;
    while (pos < html.size()) {
        const std::size_t lt = html.find('<', pos);
        const std::size_t text_end = (lt == std::string_view::npos) ? html.size() : lt;
        if (text_end > pos) append_text_segment(html.substr(pos, text_end - pos), pos, text_end);
        if (lt == std::string_view::npos) break;
        if (lt + 1U >= html.size()) {
            append_text_segment(html.substr(lt, 1U), lt, lt + 1U);
            break;
        }
        const unsigned char next_ch = static_cast<unsigned char>(html[lt + 1U]);
        if (std::isalpha(next_ch) == 0 && next_ch != '/' && next_ch != '!' && next_ch != '?') {
            append_text_segment(html.substr(lt, 1U), lt, lt + 1U);
            pos = lt + 1U;
            continue;
        }
        if (html.substr(lt, 4U) == "<!--") {
            const std::size_t end_cmt = html.find("-->", lt + 4U);
            pos = (end_cmt == std::string_view::npos) ? html.size() : (end_cmt + 3U);
            continue;
        }
        if (lt + 9U <= html.size() && detail::ascii_iequals(html.substr(lt, 9U), "<![cdata[")) {
            const std::size_t end_cdata = html.find("]]>", lt + 9U);
            pos = (end_cdata == std::string_view::npos) ? html.size() : (end_cdata + 3U);
            continue;
        }
        if (next_ch == '!' || next_ch == '?') {
            const std::size_t gt = html.find('>', lt + 2U);
            pos = (gt == std::string_view::npos) ? html.size() : (gt + 1U);
            continue;
        }
        const std::size_t gt = detail::find_tag_end(html, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw_inner = html.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty()) continue;

        if (raw_inner[0] == '/') {
            const std::string_view close_inner = sentinel::trim_ascii(raw_inner.substr(1U));
            std::size_t name_end = 0U;
            while (name_end < close_inner.size() &&
                   std::isspace(static_cast<unsigned char>(close_inner[name_end])) == 0 &&
                   close_inner[name_end] != '/') {
                ++name_end;
            }
            const std::string tag_name = sentinel::to_lower_ascii(close_inner.substr(0U, name_end));
            const bool closing_top = (!stack.empty() && stack.back().tag == tag_name);
            if (detail::is_block_boundary_tag(tag_name)) flush_block(pos, closing_top);
            for (std::size_t idx = stack.size(); idx > 0U; --idx) {
                if (stack[idx - 1U].tag == tag_name) {
                    while (stack.size() >= idx) pop_top(pos);
                    break;
                }
            }
            continue;
        }

        ParsedAttrs attrs;
        const ParsedStartTag start_tag = parse_start_tag(raw_inner, &attrs);
        const std::string tag_name = sentinel::to_lower_ascii(start_tag.raw_name);
        if (tag_name.empty()) continue;
        const detail::ForeignNs parent_child_ns =
            stack.empty() ? detail::ForeignNs::Html : stack.back().child_ns;
        const auto [elem_own_ns, elem_child_ns] =
            detail::resolve_element_namespaces(parent_child_ns, tag_name, attrs.encoding);
        const bool in_foreign = (elem_own_ns != detail::ForeignNs::Html);
        const bool self_closing = in_foreign
            ? start_tag.self_closing
            : (detail::is_void_tag(tag_name) ||
               (start_tag.self_closing && !detail::is_non_self_closing_html_tag(tag_name)));

        if (tag_name == "script") {
            ++doc.metadata.script_count;
            if (in_foreign && start_tag.self_closing) {
                continue;
            }
            const std::size_t close_pos = detail::find_closing_raw_tag(html, pos, "script");
            if (detail::contains_ci(attrs.type, "ld+json")) {
                parse_json_ld_metadata(html.substr(pos, close_pos - pos), doc.metadata);
            }
            const std::size_t close_gt =
                (close_pos < html.size()) ? html.find('>', close_pos) : std::string_view::npos;
            pos = (close_gt == std::string_view::npos) ? html.size() : (close_gt + 1U);
            continue;
        }
        if (tag_name == "style") {
            if (in_foreign && start_tag.self_closing) {
                continue;
            }
            const std::size_t close_pos = detail::find_closing_raw_tag(html, pos, "style");
            const std::size_t close_gt =
                (close_pos < html.size()) ? html.find('>', close_pos) : std::string_view::npos;
            pos = (close_gt == std::string_view::npos) ? html.size() : (close_gt + 1U);
            continue;
        }
        if (!in_foreign && tag_name == "title") {
            const std::size_t close_pos = detail::find_closing_raw_tag(html, pos, "title");
            if (doc.metadata.title.empty() && close_pos > pos) {
                doc.metadata.title = detail::normalize_whitespace(
                    decode_html_entities(html.substr(pos, close_pos - pos)), false);
            }
            const std::size_t close_gt =
                (close_pos < html.size()) ? html.find('>', close_pos) : std::string_view::npos;
            pos = (close_gt == std::string_view::npos) ? html.size() : (close_gt + 1U);
            continue;
        }
        if (!in_foreign && tag_name == "textarea") {
            const std::size_t close_pos = detail::find_closing_raw_tag(html, pos, "textarea");
            if (close_pos > pos) {
                append_text_segment(html.substr(pos, close_pos - pos), pos, close_pos);
            }
            const std::size_t close_gt =
                (close_pos < html.size()) ? html.find('>', close_pos) : std::string_view::npos;
            pos = (close_gt == std::string_view::npos) ? html.size() : (close_gt + 1U);
            continue;
        }
        if (detail::is_nestable_noise_tag(tag_name)) {
            if (!self_closing) pos = detail::skip_nested_element(html, pos, tag_name);
            continue;
        }
        if (tag_name == "base" && !attrs.href.empty() && doc.metadata.base_href.empty()) {
            const std::string resolved_base = resolve_html_url(source_url, attrs.href);
            if (!resolved_base.empty()) {
                doc.metadata.base_href = std::string(sentinel::trim_ascii(decode_html_entities(attrs.href)));
                doc.effective_base_url = resolved_base;
            }
            continue;
        }
        if (tag_name == "meta") {
            const std::string decoded_content =
                detail::normalize_whitespace(decode_html_entities(attrs.content), false);
            if (!decoded_content.empty()) {
                if ((detail::is_meta_author_key(attrs.name) || detail::is_meta_author_key(attrs.property) ||
                     detail::ascii_iequals(attrs.itemprop, "author")) &&
                    (doc.metadata.author.empty() ||
                     (doc.metadata.author_from_json_ld && !doc.metadata.json_ld_author_from_article)) &&
                    !detail::looks_like_http_url(decoded_content)) {
                    doc.metadata.author = decoded_content;
                    doc.metadata.author_from_json_ld = false;
                } else if (detail::ascii_iequals(attrs.name, "description") && doc.metadata.description.empty()) {
                    doc.metadata.description = decoded_content;
                } else if ((detail::ascii_iequals(attrs.property, "og:title") ||
                            detail::ascii_iequals(attrs.itemprop, "headline")) &&
                           doc.metadata.og_title.empty()) {
                    doc.metadata.og_title = decoded_content;
                } else if (detail::ascii_iequals(attrs.property, "og:site_name") &&
                           doc.metadata.site_name.empty()) {
                    doc.metadata.site_name = decoded_content;
                } else if (detail::ascii_iequals(attrs.property, "og:type")) {
                    if (detail::contains_ci(decoded_content, "article")) doc.metadata.has_og_article = true;
                    else if (detail::contains_ci(decoded_content, "product")) doc.metadata.has_og_product = true;
                } else if ((detail::is_meta_date_key(attrs.property) || detail::is_meta_date_key(attrs.name) ||
                            detail::ascii_iequals(attrs.itemprop, "datepublished") ||
                            detail::ascii_iequals(attrs.itemprop, "datecreated")) &&
                           (doc.metadata.published_at.empty() ||
                            (doc.metadata.published_at_from_json_ld &&
                             !doc.metadata.json_ld_published_at_from_article))) {
                    doc.metadata.published_at = decoded_content;
                    doc.metadata.published_at_from_json_ld = false;
                } else if (detail::contains_ci(attrs.property, "product:price")) {
                    ++doc.metadata.price_marker_count;
                }
            }
            continue;
        }
        if (tag_name == "link") {
            if (detail::ascii_iequals(attrs.rel, "canonical") && doc.metadata.canonical_url.empty()) {
                doc.metadata.canonical_url = std::string(attrs.href);
            } else if (!attrs.href.empty() && !attrs.rel.empty()) {
                const std::string resolved = resolve_html_url(doc.effective_base_url, attrs.href);
                if (!resolved.empty()) {
                    HtmlLink lnk;
                    lnk.resolved_url = resolved;
                    lnk.rel = std::string(attrs.rel);
                    lnk.raw_byte_offset = lt;
                    lnk.raw_byte_end = pos;
                    lnk.from_head_link_tag = true;
                    lnk.anchor_block_index = 0U;
                    bool rp = false;
                    bool rn = false;
                    bool rt = false;
                    detail::parse_w3c_rel_tokens(lnk.rel, rp, rn, rt);
                    classify_link_navigation_cues(
                        {}, lnk.rel, lnk.is_prev_cue, lnk.is_next_cue, lnk.is_toc_cue, lnk.resolved_url);
                    if (rp || rn || rt || lnk.is_prev_cue || lnk.is_next_cue || lnk.is_toc_cue) {
                        doc.links.push_back(std::move(lnk));
                    }
                }
            }
            continue;
        }
        if (tag_name == "source" && picture_depth > 0 && pending_picture_srcset.empty()) {
            const std::string_view cand = !attrs.data_srcset.empty() ? attrs.data_srcset : attrs.srcset;
            if (!cand.empty()) pending_picture_srcset = std::string(cand);
            continue;
        }
        if (tag_name == "img") {
            RawImgAttrs rimg{
                attrs.src, attrs.srcset, attrs.data_original, attrs.data_lazy_src,
                attrs.data_src, attrs.data_actualsrc, attrs.data_echo, attrs.data_url,
                attrs.data_lazyload, attrs.data_srcset, pending_picture_srcset,
                attrs.alt, attrs.width, attrs.height, attrs.cls, attrs.id};
            const auto cls_toks = detail::tokenize_class_and_id(attrs.cls, attrs.id);
            auto built_img = build_html_image(
                rimg,
                doc.effective_base_url,
                lt,
                pos,
                static_cast<std::uint16_t>(std::min<std::size_t>(stack.size() + 1U, 65535U)),
                build_dom_path(stack, "img", cls_toks.empty() ? std::string_view{} : std::string_view(cls_toks[0])),
                article_depth > 0,
                main_depth > 0,
                nav_aside_depth > 0,
                header_footer_depth > 0);
            built_img.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
            built_img.anchor_block_index = static_cast<std::uint32_t>(doc.blocks.size());
            built_img.class_tokens = cls_toks;
            built_img.is_data_uri = detail::contains_ci(attrs.src, "data:");
            doc.images.push_back(std::move(built_img));
            continue;
        }
        if (tag_name == "time" && !attrs.datetime.empty() &&
            (doc.metadata.published_at.empty() ||
             (doc.metadata.published_at_from_json_ld &&
              !doc.metadata.json_ld_published_at_from_article))) {
            doc.metadata.published_at = detail::normalize_whitespace(decode_html_entities(attrs.datetime), false);
            doc.metadata.published_at_from_json_ld = false;
        }
        if (tag_name == "form") ++doc.metadata.form_count;
        if (tag_name == "nav") ++doc.metadata.nav_count;
        if (detail::matches_price_hint(attrs.cls) || detail::matches_price_hint(attrs.id) ||
            detail::ascii_iequals(attrs.itemprop, "price")) ++doc.metadata.price_marker_count;
        if (detail::matches_cart_hint(attrs.cls) || detail::matches_cart_hint(attrs.id)) {
            ++doc.metadata.add_to_cart_marker_count;
        }

        if (tag_name == "br") {
            std::size_t look = pos;
            while (look < html.size() && std::isspace(static_cast<unsigned char>(html[look])) != 0) {
                ++look;
            }
            const bool double_br =
                look + 3U <= html.size() && html[look] == '<' &&
                detail::ascii_iequals(html.substr(look + 1U, 2U), "br") &&
                (look + 3U == html.size() || html[look + 3U] == '>' || html[look + 3U] == '/' ||
                 std::isspace(static_cast<unsigned char>(html[look + 3U])) != 0);
            if (double_br) {
                flush_block(lt, false);
                const std::size_t gt2 = detail::find_tag_end(html, look + 1U);
                if (gt2 != std::string_view::npos) pos = gt2 + 1U;
            } else if (!current_text.empty() && current_text.back() != ' ') {
                current_text.push_back(' ');
            }
            continue;
        }

        if (tag_name == "pre" && !self_closing) {
            flush_block(lt, false);
            const std::string_view parent_cls =
                stack.empty() ? std::string_view{} : std::string_view(stack.back().raw_cls);
            const ExtractedPreResult pre_res = parse_pre_subtree(
                html, pos, attrs.cls, attrs.data_lang, attrs.data_language, parent_cls);
            const auto cls_toks = detail::tokenize_class_and_id(attrs.cls, attrs.id);
            emit_prebuilt_block(
                HtmlTagKind::pre, pre_res.code_text, pre_res.code_language, lt, pre_res.end_pos, 0U,
                "pre", cls_toks,
                detail::matches_boiler_hint(attrs.cls) || detail::matches_boiler_hint(attrs.id),
                detail::matches_content_hint(attrs.cls) || detail::matches_content_hint(attrs.id));
            pos = pre_res.end_pos;
            continue;
        }
        if (tag_name == "table" && !self_closing) {
            flush_block(lt, false);
            const std::string_view parent_cls =
                stack.empty() ? std::string_view{} : std::string_view(stack.back().raw_cls);
            const ExtractedTableResult tbl_res =
                parse_table_subtree(html, pos, attrs.cls, attrs.id, parent_cls, attrs.role);
            if (!tbl_res.is_layout_table) {
                const auto cls_toks = detail::tokenize_class_and_id(attrs.cls, attrs.id);
                emit_prebuilt_block(
                    tbl_res.is_code_gutter_table ? HtmlTagKind::pre : HtmlTagKind::table,
                    tbl_res.content, tbl_res.code_language, lt, tbl_res.end_pos, tbl_res.link_char_count,
                    "table", cls_toks,
                    detail::matches_boiler_hint(attrs.cls) || detail::matches_boiler_hint(attrs.id),
                    detail::matches_content_hint(attrs.cls) || detail::matches_content_hint(attrs.id));
                if (!tbl_res.is_code_gutter_table) {
                    scan_table_media_and_links(pos, tbl_res.end_pos, cls_toks);
                }
                pos = tbl_res.end_pos;
                continue;
            }
        }
        if (detail::is_block_boundary_tag(tag_name)) flush_block(lt, false);

        if (!self_closing && stack.size() < kMaxDomDepth) {
            DomNode node;
            node.node_id = next_node_id++;
            node.tag = tag_name;
            node.kind = detail::classify_tag(tag_name);
            node.child_ns = elem_child_ns;
            node.open_lt = lt;
            node.boiler_hint = detail::matches_boiler_hint(attrs.cls) || detail::matches_boiler_hint(attrs.id);
            node.content_hint = !node.boiler_hint &&
                (detail::matches_content_hint(attrs.cls) || detail::matches_content_hint(attrs.id));
            node.class_tokens = detail::tokenize_class_and_id(attrs.cls, attrs.id);
            node.raw_cls = std::string(attrs.cls);
            if (tag_name == "article") ++article_depth;
            if (tag_name == "main") ++main_depth;
            if (tag_name == "nav" || tag_name == "aside") ++nav_aside_depth;
            if (tag_name == "header" || tag_name == "footer") ++header_footer_depth;
            if (tag_name == "a") {
                ++link_depth;
                ActiveLink al;
                al.open_lt = lt;
                al.href = std::string(attrs.href);
                al.rel = std::string(attrs.rel);
                al.cls = std::string(attrs.cls);
                al.id = std::string(attrs.id);
                al.accessible_label = !attrs.aria_label.empty()
                    ? std::string(attrs.aria_label)
                    : std::string(attrs.title_attr);
                al.dom_depth = static_cast<std::uint16_t>(std::min<std::size_t>(stack.size() + 1U, 65535U));
                al.parent_node_id = stack.empty() ? 0U : stack.back().node_id;
                al.anchor_block_index = static_cast<std::uint32_t>(doc.blocks.size());
                al.dom_path = build_dom_path(
                    stack, "a",
                    node.class_tokens.empty() ? std::string_view{} : std::string_view(node.class_tokens[0]));
                al.class_tokens = node.class_tokens;
                al.in_nav_or_aside = (nav_aside_depth > 0);
                active_links.push_back(std::move(al));
            }
            if (tag_name == "code") ++inline_code_depth;
            if (tag_name == "picture") {
                ++picture_depth;
                pending_picture_srcset.clear();
            }
            if (node.boiler_hint) ++boiler_depth;
            if (node.content_hint) ++content_depth;
            stack.push_back(std::move(node));
        }
    }

    flush_block(html.size(), false);
    while (!stack.empty()) pop_top(html.size());
    detail::finalize_dom_topology(doc, block_ancestor_paths);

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
    if (!ref_title.empty()) compute_document_title_overlaps(doc.blocks, ref_title);

    if (doc.total_text_chars == 0U) doc.detected_language = "unknown";
    else if (doc.total_cjk_chars * 5U >= doc.total_text_chars) doc.detected_language = "zh";
    else if (doc.total_ascii_words > 0U) doc.detected_language = "en";
    else doc.detected_language = "unknown";
    return doc;
}

}

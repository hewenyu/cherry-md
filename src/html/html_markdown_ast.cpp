#include "html_markdown_ast.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html_cherry_internal.hpp"
#include "html_scan_utils.hpp"
#include "sentinel/html/html_media_links.hpp"
#include "sentinel/html/html_parser.hpp"
#include "sentinel/html/html_table_code.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html::detail {

namespace {

constexpr std::size_t kMaxAstDepth = 256U;

bool is_md_void_tag(std::string_view tag) noexcept {
    return is_void_tag(tag) || tag == "source" || tag == "wbr" || tag == "col";
}

CherryTagAttrs make_md_cherry_attrs(const MdNode& elem) noexcept {
    CherryTagAttrs cattrs;
    cattrs.base.cls = elem.attr("class");
    cattrs.base.role = elem.attr("role");
    cattrs.style = elem.attr("style");
    cattrs.has_hidden = elem.has_attr("hidden");
    cattrs.hidden = elem.attr("hidden");
    cattrs.aria_hidden = elem.attr("aria-hidden");
    cattrs.aria_modal = elem.attr("aria-modal");
    cattrs.has_open = elem.has_attr("open");
    return cattrs;
}

void parse_all_attrs(
    std::string_view attr_blob,
    std::vector<std::pair<std::string, std::string>>& out,
    bool& self_closing) {
    self_closing = false;
    std::size_t i = 0U;
    while (i < attr_blob.size()) {
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        if (i >= attr_blob.size()) break;
        if (attr_blob[i] == '/') {
            ++i;
            if (i == attr_blob.size()) {
                self_closing = true;
                break;
            }
            continue;
        }
        const std::size_t kstart = i;
        while (i < attr_blob.size() && attr_blob[i] != '=' && attr_blob[i] != '/' &&
               std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) {
            ++i;
        }
        const std::string_view raw_key = attr_blob.substr(kstart, i - kstart);
        if (raw_key.empty()) {
            ++i;
            continue;
        }
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        std::string_view raw_val{};
        if (i < attr_blob.size() && attr_blob[i] == '=') {
            ++i;
            while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
            if (i < attr_blob.size() && (attr_blob[i] == '"' || attr_blob[i] == '\'')) {
                const char quote = attr_blob[i++];
                const std::size_t vstart = i;
                while (i < attr_blob.size() && attr_blob[i] != quote) ++i;
                raw_val = attr_blob.substr(vstart, i - vstart);
                if (i < attr_blob.size()) ++i;
            } else {
                const std::size_t vstart = i;
                while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) ++i;
                raw_val = attr_blob.substr(vstart, i - vstart);
            }
        }
        std::string lkey = sentinel::to_lower_ascii(raw_key);
        if (lkey.size() >= 2U && lkey[0] == 'o' && lkey[1] == 'n') continue;
        out.emplace_back(std::move(lkey), decode_html_entities(raw_val));
    }
}

}

bool is_md_block_tag(std::string_view tag) noexcept {
    static constexpr std::array<std::string_view, 31> kBlockTags{
        "article", "aside", "blockquote", "body", "dd", "details", "div", "dl", "dt",
        "figcaption", "figure", "footer", "h1", "h2", "h3", "h4", "h5", "h6",
        "header", "hr", "li", "main", "nav", "ol", "p", "pre", "section",
        "summary", "table", "ul", "tr",
    };
    for (const auto b : kBlockTags) {
        if (tag == b) return true;
    }
    return false;
}

MdNode parse_html_to_ast(std::string_view html, std::string_view base_url) {
    struct AstFrame {
        MdNode* node{nullptr};
        std::string tag{};
        bool is_hidden{false};
    };

    MdNode root;
    std::vector<AstFrame> stack;
    stack.reserve(64U);
    stack.push_back(AstFrame{&root, {}, false});
    std::size_t hidden_depth = 0U;

    auto pop_frame = [&]() {
        if (stack.size() <= 1U) return;
        if (stack.back().is_hidden && hidden_depth > 0U) --hidden_depth;
        stack.pop_back();
    };

    auto append_text_node = [&](std::string_view raw) {
        if (raw.empty() || hidden_depth > 0U) return;
        const std::string dec = decode_html_entities(raw);
        if (dec.empty()) return;
        MdNode* parent = stack.back().node;
        if (!parent->children.empty() && parent->children.back().is_text) {
            parent->children.back().text.append(dec);
        } else {
            MdNode tn;
            tn.is_text = true;
            tn.text = dec;
            parent->children.push_back(std::move(tn));
        }
    };

    auto auto_close_for = [&](std::string_view next_tag) {
        if (stack.size() <= 1U) return;
        const std::string& top = stack.back().tag;
        if (next_tag == "li" && top == "li") {
            pop_frame();
        } else if ((next_tag == "td" || next_tag == "th") && (top == "td" || top == "th")) {
            pop_frame();
        } else if (next_tag == "tr" && (top == "td" || top == "th" || top == "tr")) {
            while (stack.size() > 1U &&
                   (stack.back().tag == "td" || stack.back().tag == "th" || stack.back().tag == "tr")) {
                pop_frame();
            }
        } else if ((next_tag == "dt" || next_tag == "dd") && (top == "dt" || top == "dd")) {
            pop_frame();
        } else if (next_tag == "p" && top == "p") {
            pop_frame();
        }
    };

    std::size_t pos = 0U;
    while (pos < html.size()) {
        const std::size_t lt = html.find('<', pos);
        const std::size_t end = (lt == std::string_view::npos) ? html.size() : lt;
        if (end > pos) append_text_node(html.substr(pos, end - pos));
        if (lt == std::string_view::npos) break;
        if (lt + 1U >= html.size()) {
            append_text_node("<");
            break;
        }
        if (html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = html.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? html.size() : (ec + 3U);
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(html[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            append_text_node("<");
            pos = lt + 1U;
            continue;
        }
        if (nxt == '!' || nxt == '?') {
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
            const std::string close_tag = sentinel::to_lower_ascii(ci.substr(0U, ne));
            for (std::size_t idx = stack.size(); idx > 1U; --idx) {
                if (stack[idx - 1U].tag == close_tag) {
                    while (stack.size() >= idx) pop_frame();
                    break;
                }
            }
            continue;
        }

        std::size_t name_end = 0U;
        while (name_end < raw_inner.size() &&
               std::isspace(static_cast<unsigned char>(raw_inner[name_end])) == 0 &&
               raw_inner[name_end] != '/') {
            ++name_end;
        }
        const std::string tag = sentinel::to_lower_ascii(raw_inner.substr(0U, name_end));
        if (tag.empty()) continue;

        MdNode elem;
        elem.tag = tag;
        elem.raw_after_open = pos;
        bool self_closing = false;
        if (name_end < raw_inner.size()) {
            parse_all_attrs(raw_inner.substr(name_end), elem.attrs, self_closing);
        }
        const bool eff_self_closing =
            is_md_void_tag(tag) || (self_closing && !is_non_self_closing_html_tag(tag));

        if (tag == "script" || tag == "style") {
            const std::size_t cp = find_closing_raw_tag(html, pos, tag);
            const std::size_t cgt = (cp < html.size()) ? html.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? html.size() : (cgt + 1U);
            continue;
        }
        if (tag == "iframe") {
            const std::size_t close_end =
                eff_self_closing ? pos : skip_nested_element(html, pos, tag);
            if (hidden_depth == 0U) {
                bool in_article_or_main = false;
                bool inside_p = false;
                for (const auto& frame : stack) {
                    if (frame.tag == "article" || frame.tag == "main") in_article_or_main = true;
                    if (frame.tag == "p") inside_p = true;
                }
                const CherryTagAttrs cattrs = make_md_cherry_attrs(elem);
                if (!is_element_hidden(tag, cattrs, in_article_or_main, false)) {
                    const std::string safe_src = sanitize_html_url(elem.attr("src"), base_url, false);
                    if (!safe_src.empty() && is_allowed_demo_iframe_url(safe_src)) {
                        const std::string_view raw_title = elem.attr("title");
                        const std::string_view raw_aria = elem.attr("aria-label");
                        const std::string cap = normalize_whitespace(
                            !raw_title.empty() ? raw_title : raw_aria, false);
                        const std::string& label = cap.empty() ? safe_src : cap;

                        MdNode link;
                        link.tag = "a";
                        link.attrs.emplace_back("href", safe_src);
                        MdNode tnode;
                        tnode.is_text = true;
                        tnode.text = label;
                        link.children.push_back(std::move(tnode));

                        MdNode* parent = stack.back().node;
                        if (inside_p) {
                            parent->children.push_back(std::move(link));
                        } else {
                            MdNode para;
                            para.tag = "p";
                            para.children.push_back(std::move(link));
                            parent->children.push_back(std::move(para));
                        }
                    }
                }
            }
            pos = close_end;
            continue;
        }
        if (is_cherry_dropped_subtree_tag(tag)) {
            if (!eff_self_closing) pos = skip_nested_element(html, pos, tag);
            continue;
        }

        auto_close_for(tag);
        bool in_article_or_main = false;
        for (const auto& frame : stack) {
            if (frame.tag == "article" || frame.tag == "main") {
                in_article_or_main = true;
                break;
            }
        }
        bool elem_hidden = false;
        if (hidden_depth == 0U) {
            const CherryTagAttrs cattrs = make_md_cherry_attrs(elem);
            const bool is_math_node =
                !elem.attr("data-sentinel-math").empty() ||
                is_math_container_tag(tag, cattrs.base.cls);
            const bool is_media_tag = (tag == "img" || tag == "picture" || tag == "figure");
            elem_hidden = is_math_node
                ? is_math_element_hidden(cattrs)
                : is_element_hidden(tag, cattrs, in_article_or_main, is_media_tag);
            if (elem_hidden && !is_math_node && !eff_self_closing) {
                const bool only_font_zero =
                    !cattrs.has_hidden &&
                    !ascii_iequals(sentinel::trim_ascii(cattrs.aria_hidden), "true") &&
                    tag != "dialog" &&
                    !ascii_iequals(sentinel::trim_ascii(cattrs.aria_modal), "true") &&
                    !ascii_iequals(sentinel::trim_ascii(cattrs.base.role), "dialog") &&
                    !is_inline_style_hidden(cattrs.style, true) &&
                    is_inline_style_hidden(cattrs.style, false);
                if (only_font_zero) {
                    const std::size_t close_end = skip_nested_element(html, pos, tag);
                    if (fragment_contains_media_tag(html.substr(pos, close_end - pos))) {
                        elem_hidden = false;
                    }
                }
            }
        }
        if (hidden_depth > 0U || elem_hidden) {
            if (!eff_self_closing) {
                if (stack.size() < kMaxAstDepth) {
                    if (elem_hidden) ++hidden_depth;
                    stack.push_back(AstFrame{nullptr, tag, elem_hidden});
                } else {
                    pos = skip_nested_element(html, pos, tag);
                }
            }
            continue;
        }

        MdNode* parent = stack.back().node;
        parent->children.push_back(std::move(elem));
        if (!eff_self_closing && stack.size() < kMaxAstDepth) {
            stack.push_back(AstFrame{&parent->children.back(), tag, false});
        }
    }
    return root;
}

std::string escape_md_url(std::string_view url) {
    std::string out;
    out.reserve(url.size() + 8U);
    for (const char ch : url) {
        if (ch == '(') out.append("%28");
        else if (ch == ')') out.append("%29");
        else if (ch == ' ') out.append("%20");
        else if (ch == '\r' || ch == '\n' || ch == '\t') continue;
        else out.push_back(ch);
    }
    return out;
}

std::string escape_md_alt(std::string_view text) {
    const std::string norm = normalize_whitespace(text, false);
    std::string out;
    out.reserve(norm.size() + 4U);
    for (const char ch : norm) {
        if (ch == '[' || ch == ']') out.push_back('\\');
        out.push_back(ch);
    }
    return out;
}

std::string escape_md_link_text(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 4U);
    for (std::size_t i = 0U; i < text.size(); ++i) {
        const char ch = text[i];
        if ((ch == '[' || ch == ']') && (i == 0U || text[i - 1U] != '\\')) out.push_back('\\');
        out.push_back(ch);
    }
    return out;
}

std::string collapse_inline_ws(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool prev_ws = false;
    for (const unsigned char ch : raw) {
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ' || ch == '\f' || ch == '\v') {
            if (!prev_ws) {
                out.push_back(' ');
                prev_ws = true;
            }
        } else {
            out.push_back(static_cast<char>(ch));
            prev_ws = false;
        }
    }
    return out;
}

std::string trim_spaces_only(std::string_view sv) {
    std::size_t s = 0U;
    while (s < sv.size() && (sv[s] == ' ' || sv[s] == '\t')) ++s;
    std::size_t e = sv.size();
    while (e > s && (sv[e - 1U] == ' ' || sv[e - 1U] == '\t')) --e;
    return std::string(sv.substr(s, e - s));
}

std::string trim_newlines_and_spaces(std::string_view sv) {
    std::size_t s = 0U;
    while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s])) != 0) ++s;
    std::size_t e = sv.size();
    while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1U])) != 0) --e;
    return std::string(sv.substr(s, e - s));
}

std::size_t find_consecutive_br_run_end(
    const std::vector<MdNode>& children,
    std::size_t br_idx) noexcept {
    std::size_t last_br = br_idx;
    std::size_t j = br_idx + 1U;
    while (j < children.size()) {
        if (children[j].is_text) {
            if (!sentinel::trim_ascii(children[j].text).empty()) break;
            ++j;
            continue;
        }
        if (children[j].tag == "br") {
            last_br = j;
            ++j;
            continue;
        }
        break;
    }
    return last_br;
}

bool node_is_pure_image_or_picture(const MdNode& node) noexcept {
    int media_count = 0;
    for (const auto& ch : node.children) {
        if (ch.is_text) {
            if (!sentinel::trim_ascii(ch.text).empty()) return false;
            continue;
        }
        if (ch.tag == "img" || ch.tag == "picture") ++media_count;
        else return false;
    }
    return media_count == 1;
}

bool node_contains_block_child(const MdNode& node) noexcept {
    for (const auto& ch : node.children) {
        if (ch.is_text) continue;
        if (is_md_block_tag(ch.tag) || node_contains_block_child(ch)) return true;
    }
    return false;
}

bool node_contains_layout_wrapper_tag(const MdNode& node) noexcept {
    for (const auto& ch : node.children) {
        if (ch.is_text) continue;
        if (is_layout_wrapper_tag(ch.tag) || node_contains_layout_wrapper_tag(ch)) {
            return true;
        }
    }
    return false;
}

std::string collect_raw_text(const MdNode& node) {
    if (node.is_text) return node.text;
    if (node.tag == "br") return "\n";
    std::string out;
    for (const auto& ch : node.children) out.append(collect_raw_text(ch));
    return out;
}

std::string collect_plain_text(const MdNode& node) {
    return normalize_whitespace(collect_raw_text(node), false);
}

std::string resolve_img_node_url(
    const MdNode& img_node,
    std::string_view picture_srcset,
    std::string_view base_url) {
    RawImgAttrs rimg{
        img_node.attr("src"), img_node.attr("srcset"), img_node.attr("data-original"),
        img_node.attr("data-lazy-src"), img_node.attr("data-src"), img_node.attr("data-actualsrc"),
        img_node.attr("data-echo"), img_node.attr("data-url"), img_node.attr("data-lazyload"),
        img_node.attr("data-srcset"), picture_srcset,
        img_node.attr("alt"), img_node.attr("width"), img_node.attr("height"),
        img_node.attr("class"), img_node.attr("id"),
    };
    const HtmlImage built = build_html_image(rimg, base_url, 0U, 0U, 0U, {}, false, false, false, false);
    if (built.resolved_url.empty() || built.is_tracker_or_placeholder) return {};
    return sanitize_html_url(built.resolved_url, base_url, false);
}

std::string find_picture_srcset(const MdNode& pic_node) {
    for (const auto& ch : pic_node.children) {
        if (!ch.is_text && ch.tag == "source") {
            const std::string_view cand =
                !ch.attr("data-srcset").empty() ? ch.attr("data-srcset") : ch.attr("srcset");
            if (!cand.empty()) return std::string(cand);
        }
    }
    return {};
}

const MdNode* find_first_img_child(const MdNode& node) noexcept {
    for (const auto& ch : node.children) {
        if (!ch.is_text && ch.tag == "img") return &ch;
    }
    return nullptr;
}

bool node_contains_renderable_media(const MdNode& node, std::string_view base_url) {
    if (node.is_text) return false;
    if (node.tag == "img") {
        return !resolve_img_node_url(node, {}, base_url).empty();
    }
    if (node.tag == "picture") {
        const std::string psrc = find_picture_srcset(node);
        const MdNode* im = find_first_img_child(node);
        return im != nullptr && !resolve_img_node_url(*im, psrc, base_url).empty();
    }
    for (const auto& ch : node.children) {
        if (node_contains_renderable_media(ch, base_url)) return true;
    }
    return false;
}

void append_heading_visible_raw(
    const MdNode& node,
    std::string_view base_url,
    std::string& out) {
    if (node.is_text) {
        out.append(node.text);
        return;
    }
    if (node.tag == "br") {
        out.push_back(' ');
        return;
    }
    if (node.tag == "a") {
        const std::string_view tr_href = sentinel::trim_ascii(node.attr("href"));
        const std::string plain = collect_plain_text(node);
        if ((tr_href.empty() || tr_href.front() == '#') &&
            is_permalink_only_text(plain) &&
            !node_contains_renderable_media(node, base_url)) {
            return;
        }
    }
    for (const auto& ch : node.children) {
        append_heading_visible_raw(ch, base_url, out);
    }
}

std::string render_pre_block_node(const MdNode& node) {
    std::string lang = detect_code_language(
        node.attr("class"), node.attr("data-lang"), node.attr("data-language"));
    if (lang.empty()) {
        for (const auto& ch : node.children) {
            if (!ch.is_text && ch.tag == "code") {
                lang = detect_code_language(
                    ch.attr("class"), ch.attr("data-lang"), ch.attr("data-language"));
                break;
            }
        }
    }
    const std::string raw = collect_raw_text(node);
    std::string norm;
    norm.reserve(raw.size());
    for (std::size_t i = 0U; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            norm.push_back('\n');
            if (i + 1U < raw.size() && raw[i + 1U] == '\n') ++i;
        } else {
            norm.push_back(raw[i]);
        }
    }
    if (trim_code_blank_lines(norm).empty()) return {};
    std::string fenced = make_code_fence(norm, lang);
    while (!fenced.empty() && fenced.back() == '\n') fenced.pop_back();
    return fenced;
}

bool try_render_code_gutter_table(
    const MdNode& table_node,
    std::string_view raw_html,
    std::string_view parent_cls,
    std::string& fenced_out) {
    fenced_out.clear();
    if (raw_html.empty() || table_node.raw_after_open == std::string_view::npos ||
        table_node.raw_after_open > raw_html.size()) {
        return false;
    }
    const ExtractedTableResult tbl_res = parse_table_subtree(
        raw_html,
        table_node.raw_after_open,
        table_node.attr("class"),
        table_node.attr("id"),
        parent_cls,
        table_node.attr("role"),
        true);
    if (tbl_res.is_layout_table || !tbl_res.is_code_gutter_table) {
        return false;
    }
    if (!tbl_res.content.empty()) {
        fenced_out = make_code_fence(tbl_res.content, tbl_res.code_language);
        while (!fenced_out.empty() && fenced_out.back() == '\n') fenced_out.pop_back();
    }
    return true;
}

std::string normalize_heading_compare_text(std::string_view raw) {
    std::string norm = normalize_whitespace(raw, false);
    auto strip_trailing = [](std::string& s, std::string_view tok, bool require_space) {
        if (s.size() >= tok.size() &&
            std::string_view(s).substr(s.size() - tok.size()) == tok) {
            if (!require_space ||
                (s.size() > tok.size() && s[s.size() - tok.size() - 1U] == ' ')) {
                s.resize(s.size() - tok.size());
                while (!s.empty() && s.back() == ' ') s.pop_back();
                return true;
            }
        }
        return false;
    };
    auto strip_leading = [](std::string& s, std::string_view tok, bool require_space) {
        if (s.size() >= tok.size() && std::string_view(s).substr(0U, tok.size()) == tok) {
            if (!require_space ||
                (s.size() > tok.size() && s[tok.size()] == ' ')) {
                s.erase(0U, tok.size());
                std::size_t lead = 0U;
                while (lead < s.size() && s[lead] == ' ') ++lead;
                if (lead > 0U) s.erase(0U, lead);
                return true;
            }
        }
        return false;
    };
    bool changed = true;
    while (changed && !norm.empty()) {
        changed = strip_trailing(norm, "#", true) ||
                  strip_trailing(norm, "\xC2\xB6", false) ||
                  strip_trailing(norm, "\xC2\xA7", false) ||
                  strip_trailing(norm, "\xF0\x9F\x94\x97", false) ||
                  strip_leading(norm, "#", true) ||
                  strip_leading(norm, "\xC2\xB6", false) ||
                  strip_leading(norm, "\xC2\xA7", false) ||
                  strip_leading(norm, "\xF0\x9F\x94\x97", false);
    }
    return norm;
}

std::string escape_gfm_table_pipes(std::string_view cell) {
    std::string out;
    out.reserve(cell.size() + 8U);
    for (std::size_t i = 0U; i < cell.size(); ++i) {
        if (cell[i] == '|' && (i == 0U || cell[i - 1U] != '\\')) out.append("\\|");
        else out.push_back(cell[i]);
    }
    return out;
}

std::string indent_multiline_block(
    std::string_view block,
    std::string_view prefix,
    bool indent_first) {
    std::string out;
    out.reserve(block.size() + prefix.size() * 4U);
    std::size_t pos = 0U;
    bool first = true;
    while (pos <= block.size()) {
        const std::size_t nl = block.find('\n', pos);
        const std::string_view line =
            (nl == std::string_view::npos) ? block.substr(pos) : block.substr(pos, nl - pos);
        if (!first) out.push_back('\n');
        if (first && !indent_first) {
            out.append(line);
        } else if (!line.empty()) {
            out.append(prefix);
            out.append(line);
        }
        first = false;
        if (nl == std::string_view::npos) break;
        pos = nl + 1U;
    }
    return out;
}

std::string prefix_blockquote(std::string_view body) {
    std::string out;
    out.reserve(body.size() + 32U);
    std::size_t pos = 0U;
    bool first = true;
    while (pos <= body.size()) {
        const std::size_t nl = body.find('\n', pos);
        const std::string_view line =
            (nl == std::string_view::npos) ? body.substr(pos) : body.substr(pos, nl - pos);
        if (!first) out.push_back('\n');
        if (line.empty()) {
            out.push_back('>');
        } else {
            out.append("> ");
            out.append(line);
        }
        first = false;
        if (nl == std::string_view::npos) break;
        pos = nl + 1U;
    }
    return out;
}

std::string collapse_blank_lines_text(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    std::size_t pos = 0U;
    bool prev_blank = false;
    bool first = true;
    while (pos <= raw.size()) {
        const std::size_t nl = raw.find('\n', pos);
        std::string_view line =
            (nl == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1U);
        if (line.empty()) {
            if (!first && !prev_blank) {
                out.push_back('\n');
                prev_blank = true;
            }
        } else {
            if (!first) out.push_back('\n');
            out.append(line);
            prev_blank = false;
            first = false;
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1U;
    }
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

}

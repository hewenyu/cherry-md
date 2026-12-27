#include "html_scan_utils.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sentinel/upstream/auth.hpp"

namespace sentinel::html::detail {

namespace {

bool is_cjk_codepoint(std::uint32_t cp) noexcept {
    return (cp >= 0x4E00U && cp <= 0x9FFFU) ||
           (cp >= 0x3400U && cp <= 0x4DBFU) ||
           (cp >= 0x3040U && cp <= 0x30FFU) ||
           (cp >= 0xAC00U && cp <= 0xD7AFU);
}

bool is_punctuation_codepoint(std::uint32_t cp) noexcept {
    if (cp <= 0x7FU) {
        return cp == '.' || cp == ',' || cp == '!' || cp == '?' || cp == ';' || cp == ':';
    }
    return cp == 0x3002U || cp == 0xFF0CU || cp == 0xFF01U || cp == 0xFF1FU ||
           cp == 0xFF1BU || cp == 0xFF1AU || cp == 0x3001U || cp == 0x300AU ||
           cp == 0x300BU || cp == 0x201CU || cp == 0x201DU;
}

}

bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0U; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool contains_ci(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) {
        return false;
    }
    for (std::size_t i = 0U; i + needle.size() <= haystack.size(); ++i) {
        if (ascii_iequals(haystack.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

std::size_t find_tag_end(std::string_view html, std::size_t from) noexcept {
    char quote = '\0';
    for (std::size_t i = from; i < html.size(); ++i) {
        const char ch = html[i];
        if (quote != '\0') {
            if (ch == quote) {
                quote = '\0';
            }
            continue;
        }
        if (ch == '"' || ch == '\'') {
            quote = ch;
        } else if (ch == '>') {
            return i;
        }
    }
    return std::string_view::npos;
}

std::size_t find_closing_raw_tag(
    std::string_view html,
    std::size_t from,
    std::string_view tag) noexcept {
    std::size_t pos = from;
    while (pos < html.size()) {
        const std::size_t lt = html.find('<', pos);
        if (lt == std::string_view::npos) {
            return html.size();
        }
        if (lt + 2U + tag.size() <= html.size() && html[lt + 1U] == '/' &&
            ascii_iequals(html.substr(lt + 2U, tag.size()), tag)) {
            const std::size_t after = lt + 2U + tag.size();
            if (after == html.size() || html[after] == '>' || html[after] == '/' ||
                std::isspace(static_cast<unsigned char>(html[after])) != 0) {
                return lt;
            }
        }
        pos = lt + 1U;
    }
    return html.size();
}

SubTagInfo parse_sub_start_tag(std::string_view raw_inner) noexcept {
    SubTagInfo info;
    std::size_t name_end = 0U;
    while (name_end < raw_inner.size() &&
           std::isspace(static_cast<unsigned char>(raw_inner[name_end])) == 0 &&
           raw_inner[name_end] != '/') {
        ++name_end;
    }
    info.raw_name = raw_inner.substr(0U, name_end);
    std::size_t i = name_end;
    while (i < raw_inner.size()) {
        while (i < raw_inner.size() && std::isspace(static_cast<unsigned char>(raw_inner[i])) != 0) {
            ++i;
        }
        if (i >= raw_inner.size()) {
            break;
        }
        if (raw_inner[i] == '/') {
            ++i;
            if (i == raw_inner.size()) {
                info.self_closing = true;
                break;
            }
            continue;
        }
        const std::size_t ks = i;
        while (i < raw_inner.size() && raw_inner[i] != '=' && raw_inner[i] != '/' &&
               std::isspace(static_cast<unsigned char>(raw_inner[i])) == 0) {
            ++i;
        }
        const std::string_view key = raw_inner.substr(ks, i - ks);
        if (key.empty()) {
            ++i;
            continue;
        }
        while (i < raw_inner.size() && std::isspace(static_cast<unsigned char>(raw_inner[i])) != 0) {
            ++i;
        }
        std::string_view val{};
        if (i < raw_inner.size() && raw_inner[i] == '=') {
            ++i;
            while (i < raw_inner.size() && std::isspace(static_cast<unsigned char>(raw_inner[i])) != 0) {
                ++i;
            }
            if (i < raw_inner.size() && (raw_inner[i] == '"' || raw_inner[i] == '\'')) {
                const char q = raw_inner[i++];
                const std::size_t vs = i;
                while (i < raw_inner.size() && raw_inner[i] != q) {
                    ++i;
                }
                val = raw_inner.substr(vs, i - vs);
                if (i < raw_inner.size()) {
                    ++i;
                }
            } else {
                const std::size_t vs = i;
                while (i < raw_inner.size() && std::isspace(static_cast<unsigned char>(raw_inner[i])) == 0) {
                    ++i;
                }
                val = raw_inner.substr(vs, i - vs);
            }
        }
        if (ascii_iequals(key, "class")) info.cls = val;
        else if (ascii_iequals(key, "data-lang")) info.data_lang = val;
        else if (ascii_iequals(key, "data-language")) info.data_language = val;
        else if (ascii_iequals(key, "colspan")) info.colspan = val;
    }
    return info;
}

bool is_html_encoding_value(std::string_view val) {
    const std::string decoded = decode_html_entities(val);
    const std::string_view trimmed = sentinel::trim_ascii(decoded);
    return ascii_iequals(trimmed, "text/html") ||
           ascii_iequals(trimmed, "application/xhtml+xml");
}

std::string_view extract_attr_value(
    std::string_view attr_blob,
    std::string_view target_key) noexcept {
    std::size_t i = 0U;
    while (i < attr_blob.size()) {
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) {
            ++i;
        }
        if (i >= attr_blob.size()) {
            break;
        }
        if (attr_blob[i] == '/') {
            ++i;
            continue;
        }
        const std::size_t ks = i;
        while (i < attr_blob.size() && attr_blob[i] != '=' && attr_blob[i] != '/' &&
               std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) {
            ++i;
        }
        const std::string_view key = attr_blob.substr(ks, i - ks);
        if (key.empty()) {
            ++i;
            continue;
        }
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) {
            ++i;
        }
        std::string_view val{};
        if (i < attr_blob.size() && attr_blob[i] == '=') {
            ++i;
            while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) {
                ++i;
            }
            if (i < attr_blob.size() && (attr_blob[i] == '"' || attr_blob[i] == '\'')) {
                const char q = attr_blob[i++];
                const std::size_t vs = i;
                while (i < attr_blob.size() && attr_blob[i] != q) {
                    ++i;
                }
                val = attr_blob.substr(vs, i - vs);
                if (i < attr_blob.size()) {
                    ++i;
                }
            } else {
                const std::size_t vs = i;
                while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) {
                    ++i;
                }
                val = attr_blob.substr(vs, i - vs);
            }
        }
        if (ascii_iequals(key, target_key)) {
            return val;
        }
    }
    return {};
}

std::pair<ForeignNs, ForeignNs> resolve_element_namespaces(
    ForeignNs parent_child_ns,
    std::string_view lower_tag,
    std::string_view raw_encoding_attr) {
    ForeignNs elem_own_ns = ForeignNs::Html;
    if (parent_child_ns == ForeignNs::Html) {
        if (lower_tag == "svg") {
            elem_own_ns = ForeignNs::Svg;
        } else if (lower_tag == "math") {
            elem_own_ns = ForeignNs::Math;
        } else {
            elem_own_ns = ForeignNs::Html;
        }
    } else if (parent_child_ns == ForeignNs::MathTextIntegration) {
        if (lower_tag == "mglyph" || lower_tag == "malignmark") {
            elem_own_ns = ForeignNs::Math;
        } else if (lower_tag == "svg") {
            elem_own_ns = ForeignNs::Svg;
        } else if (lower_tag == "math") {
            elem_own_ns = ForeignNs::Math;
        } else {
            elem_own_ns = ForeignNs::Html;
        }
    } else if (parent_child_ns == ForeignNs::MathAnnotationXml) {
        if (lower_tag == "svg") {
            elem_own_ns = ForeignNs::Svg;
        } else {
            elem_own_ns = ForeignNs::Math;
        }
    } else {
        elem_own_ns = parent_child_ns;
    }

    ForeignNs elem_child_ns = ForeignNs::Html;
    if (elem_own_ns == ForeignNs::Html) {
        elem_child_ns = ForeignNs::Html;
    } else if (elem_own_ns == ForeignNs::Svg) {
        if (lower_tag == "foreignobject" || lower_tag == "desc" || lower_tag == "title") {
            elem_child_ns = ForeignNs::Html;
        } else {
            elem_child_ns = ForeignNs::Svg;
        }
    } else {
        if (lower_tag == "mi" || lower_tag == "mo" || lower_tag == "mn" ||
            lower_tag == "ms" || lower_tag == "mtext") {
            elem_child_ns = ForeignNs::MathTextIntegration;
        } else if (lower_tag == "annotation-xml") {
            elem_child_ns = is_html_encoding_value(raw_encoding_attr)
                ? ForeignNs::Html
                : ForeignNs::MathAnnotationXml;
        } else {
            elem_child_ns = ForeignNs::Math;
        }
    }
    return {elem_own_ns, elem_child_ns};
}

std::size_t skip_nested_element(
    std::string_view html,
    std::size_t from,
    std::string_view tag) {
    std::size_t pos = from;
    std::size_t depth = 1U;
    std::vector<ForeignStackEntry> ns_stack;
    if (ascii_iequals(tag, "svg")) {
        ns_stack.push_back(ForeignStackEntry{"svg", ForeignNs::Svg, ForeignNs::Svg});
    } else if (ascii_iequals(tag, "math")) {
        ns_stack.push_back(ForeignStackEntry{"math", ForeignNs::Math, ForeignNs::Math});
    }
    while (pos < html.size() && depth > 0U) {
        const std::size_t lt = html.find('<', pos);
        if (lt == std::string_view::npos || lt + 1U >= html.size()) {
            return html.size();
        }
        if (html.substr(lt, 4U) == "<!--") {
            const std::size_t end_cmt = html.find("-->", lt + 4U);
            pos = (end_cmt == std::string_view::npos) ? html.size() : (end_cmt + 3U);
            continue;
        }
        if (lt + 9U <= html.size() && ascii_iequals(html.substr(lt, 9U), "<![cdata[")) {
            const std::size_t end_cdata = html.find("]]>", lt + 9U);
            pos = (end_cdata == std::string_view::npos) ? html.size() : (end_cdata + 3U);
            continue;
        }
        const unsigned char next_ch = static_cast<unsigned char>(html[lt + 1U]);
        if (next_ch == '!' || next_ch == '?') {
            const std::size_t gt = html.find('>', lt + 2U);
            pos = (gt == std::string_view::npos) ? html.size() : (gt + 1U);
            continue;
        }
        if (next_ch == '/') {
            const std::size_t gt = find_tag_end(html, lt + 1U);
            if (gt == std::string_view::npos) {
                return html.size();
            }
            const std::string_view inner = sentinel::trim_ascii(html.substr(lt + 2U, gt - lt - 2U));
            std::size_t name_end = 0U;
            while (name_end < inner.size() &&
                   std::isspace(static_cast<unsigned char>(inner[name_end])) == 0 &&
                   inner[name_end] != '/') {
                ++name_end;
            }
            const std::string_view cname = inner.substr(0U, name_end);
            if (!ns_stack.empty()) {
                const std::string lower_cname = sentinel::to_lower_ascii(cname);
                for (std::size_t idx = ns_stack.size(); idx > 0U; --idx) {
                    if (ns_stack[idx - 1U].tag == lower_cname) {
                        ns_stack.resize(idx - 1U);
                        break;
                    }
                }
            }
            if (ascii_iequals(cname, tag)) {
                --depth;
            }
            pos = gt + 1U;
            continue;
        }
        if (std::isalpha(next_ch) != 0) {
            const std::size_t gt = find_tag_end(html, lt + 1U);
            if (gt == std::string_view::npos) {
                return html.size();
            }
            const std::string_view raw_inner = html.substr(lt + 1U, gt - lt - 1U);
            const SubTagInfo st = parse_sub_start_tag(raw_inner);
            pos = gt + 1U;
            const ForeignNs parent_child_ns =
                ns_stack.empty() ? ForeignNs::Html : ns_stack.back().child_ns;
            const std::string lower_name = sentinel::to_lower_ascii(st.raw_name);
            const std::string_view attr_blob =
                (st.raw_name.size() < raw_inner.size())
                    ? raw_inner.substr(st.raw_name.size())
                    : std::string_view{};
            const std::string_view enc =
                (lower_name == "annotation-xml")
                    ? extract_attr_value(attr_blob, "encoding")
                    : std::string_view{};
            const auto [elem_own_ns, elem_child_ns] =
                resolve_element_namespaces(parent_child_ns, lower_name, enc);
            const bool in_foreign = (elem_own_ns != ForeignNs::Html);
            if (lower_name == "script" || lower_name == "style") {
                if (in_foreign && st.self_closing) {
                    continue;
                }
                const std::size_t close_pos = find_closing_raw_tag(html, pos, lower_name);
                const std::size_t close_gt =
                    (close_pos < html.size()) ? html.find('>', close_pos) : std::string_view::npos;
                pos = (close_gt == std::string_view::npos) ? html.size() : (close_gt + 1U);
                continue;
            }
            if (!in_foreign && (lower_name == "textarea" || lower_name == "title")) {
                const std::size_t close_pos = find_closing_raw_tag(html, pos, lower_name);
                const std::size_t close_gt =
                    (close_pos < html.size()) ? html.find('>', close_pos) : std::string_view::npos;
                pos = (close_gt == std::string_view::npos) ? html.size() : (close_gt + 1U);
                continue;
            }
            const bool eff_self_closing =
                in_foreign ? st.self_closing : is_html_void_tag(lower_name);
            if (ascii_iequals(st.raw_name, tag) && !eff_self_closing) {
                ++depth;
            }
            if (!eff_self_closing && ns_stack.size() < 512U &&
                (!ns_stack.empty() || in_foreign)) {
                ns_stack.push_back(ForeignStackEntry{
                    lower_name,
                    elem_own_ns,
                    elem_child_ns,
                });
            }
            continue;
        }
        pos = lt + 1U;
    }
    return pos;
}

bool has_exact_css_class(
    std::string_view cls,
    std::span<const std::string_view> targets) noexcept {
    std::size_t i = 0U;
    while (i < cls.size()) {
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])) != 0) {
            ++i;
        }
        const std::size_t start = i;
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])) == 0) {
            ++i;
        }
        if (i > start) {
            const std::string_view tok = cls.substr(start, i - start);
            for (const auto target : targets) {
                if (ascii_iequals(tok, target)) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool is_gutter_class(std::string_view cls) noexcept {
    static constexpr std::array<std::string_view, 9> kGutter{
        "line-numbers",
        "line-numbers-rows",
        "hljs-ln-numbers",
        "blob-num",
        "linenos",
        "linenodiv",
        "line-number",
        "gutter",
        "code-gutter",
    };
    return has_exact_css_class(cls, kGutter);
}

std::string trim_code_blank_lines(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0U; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            out.push_back('\n');
            if (i + 1U < raw.size() && raw[i + 1U] == '\n') {
                ++i;
            }
        } else {
            out.push_back(raw[i]);
        }
    }
    std::size_t start = 0U;
    while (start < out.size()) {
        const std::size_t nl = out.find('\n', start);
        const std::size_t line_end = (nl == std::string::npos) ? out.size() : nl;
        bool all_ws = true;
        for (std::size_t j = start; j < line_end; ++j) {
            if (out[j] != ' ' && out[j] != '\t') {
                all_ws = false;
                break;
            }
        }
        if (!all_ws) {
            break;
        }
        if (nl == std::string::npos) {
            return {};
        }
        start = nl + 1U;
    }
    std::size_t end = out.size();
    while (end > start) {
        const std::size_t prev_nl = out.rfind('\n', end - 1U);
        const std::size_t line_start =
            (prev_nl == std::string::npos || prev_nl < start) ? start : (prev_nl + 1U);
        bool all_ws = true;
        for (std::size_t j = line_start; j < end; ++j) {
            if (out[j] != ' ' && out[j] != '\t' && out[j] != '\n') {
                all_ws = false;
                break;
            }
        }
        if (!all_ws) {
            break;
        }
        end = (prev_nl == std::string::npos || prev_nl < start) ? start : prev_nl;
    }
    return out.substr(start, end - start);
}

bool is_html_void_tag(std::string_view lower_tag) noexcept {
    static constexpr std::array<std::string_view, 15> kVoid{
        "area", "base", "br", "col", "embed", "hr", "img", "input",
        "keygen", "link", "meta", "param", "source", "track", "wbr",
    };
    for (const auto v : kVoid) {
        if (lower_tag == v) return true;
    }
    return false;
}

bool is_safe_trace_span_inline_tag(std::string_view lower_tag) noexcept {
    static constexpr std::array<std::string_view, 49> kInline{
        "a", "abbr", "acronym", "audio", "b", "bdi", "bdo", "big", "button",
        "canvas", "cite", "code", "data", "datalist", "del", "dfn", "em",
        "font", "i", "ins", "kbd", "label", "map", "mark", "math", "meter",
        "nobr", "output", "picture", "progress", "q", "ruby", "s", "samp",
        "select", "slot", "small", "span", "strike", "strong", "sub", "sup",
        "svg", "textarea", "time", "tt", "u", "var", "video",
    };
    for (const auto t : kInline) {
        if (lower_tag == t) return true;
    }
    return false;
}

bool is_safe_trace_span_void_tag(std::string_view lower_tag) noexcept {
    static constexpr std::array<std::string_view, 4> kVoid{
        "br", "img", "input", "wbr",
    };
    for (const auto t : kVoid) {
        if (lower_tag == t) return true;
    }
    return false;
}

bool is_unsafe_foreign_trace_tag(std::string_view lower_tag) noexcept {
    static constexpr std::array<std::string_view, 10> kUnsafe{
        "applet", "body", "embed", "head", "html",
        "iframe", "noscript", "object", "script", "style",
    };
    for (const auto t : kUnsafe) {
        if (lower_tag == t) return true;
    }
    return false;
}

bool is_void_tag(std::string_view tag) noexcept {
    return is_html_void_tag(tag);
}

bool is_non_self_closing_html_tag(std::string_view tag) noexcept {
    return tag == "script" || tag == "style" || tag == "iframe" ||
           tag == "noscript" || tag == "textarea" || tag == "title" ||
           tag == "template";
}

bool is_nestable_noise_tag(std::string_view tag) noexcept {
    return tag == "svg" || tag == "noscript" || tag == "iframe" || tag == "template";
}

HtmlTagKind classify_tag(std::string_view tag) noexcept {
    if (tag == "h1") return HtmlTagKind::h1;
    if (tag == "h2") return HtmlTagKind::h2;
    if (tag == "h3") return HtmlTagKind::h3;
    if (tag == "h4") return HtmlTagKind::h4;
    if (tag == "h5") return HtmlTagKind::h5;
    if (tag == "h6") return HtmlTagKind::h6;
    if (tag == "p") return HtmlTagKind::p;
    if (tag == "article") return HtmlTagKind::article;
    if (tag == "section") return HtmlTagKind::section;
    if (tag == "li") return HtmlTagKind::li;
    if (tag == "pre") return HtmlTagKind::pre;
    if (tag == "code") return HtmlTagKind::code;
    if (tag == "blockquote") return HtmlTagKind::blockquote;
    if (tag == "table") return HtmlTagKind::table;
    if (tag == "td") return HtmlTagKind::td;
    if (tag == "th") return HtmlTagKind::th;
    if (tag == "div") return HtmlTagKind::div;
    if (tag == "span") return HtmlTagKind::span;
    return HtmlTagKind::unknown;
}

bool is_block_boundary_tag(std::string_view tag) noexcept {
    return tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" || tag == "h5" || tag == "h6" ||
           tag == "p" || tag == "article" || tag == "section" || tag == "li" || tag == "pre" ||
           tag == "blockquote" || tag == "td" || tag == "th" || tag == "div" || tag == "main" ||
           tag == "nav" || tag == "aside" || tag == "header" || tag == "footer" || tag == "ul" ||
           tag == "ol" || tag == "tr" || tag == "table" || tag == "br" || tag == "hr";
}

bool matches_boiler_hint(std::string_view cls_or_id) noexcept {
    static constexpr std::array<std::string_view, 17> kHints{
        "nav", "sidebar", "footer", "menu", "cookie", "advert", "ad-", "ads-",
        "promo", "share", "related", "comment", "breadcrumb", "recommend", "popup", "modal", "banner",
    };
    for (const auto h : kHints) {
        if (contains_ci(cls_or_id, h)) return true;
    }
    return false;
}

bool matches_content_hint(std::string_view cls_or_id) noexcept {
    if (matches_boiler_hint(cls_or_id)) return false;
    static constexpr std::array<std::string_view, 10> kHints{
        "article", "content", "post", "entry", "story", "main", "markdown", "prose", "body", "detail",
    };
    for (const auto h : kHints) {
        if (contains_ci(cls_or_id, h)) return true;
    }
    return false;
}

bool matches_price_hint(std::string_view cls_or_id) noexcept {
    return contains_ci(cls_or_id, "price") || contains_ci(cls_or_id, "sku") ||
           contains_ci(cls_or_id, "product");
}

bool matches_cart_hint(std::string_view cls_or_id) noexcept {
    return contains_ci(cls_or_id, "cart") || contains_ci(cls_or_id, "checkout") ||
           contains_ci(cls_or_id, "buy-now") || contains_ci(cls_or_id, "add-to-bag");
}

bool looks_like_http_url(std::string_view s) noexcept {
    return (s.size() >= 7U && ascii_iequals(s.substr(0U, 7U), "http://")) ||
           (s.size() >= 8U && ascii_iequals(s.substr(0U, 8U), "https://"));
}

bool is_meta_author_key(std::string_view key) noexcept {
    static constexpr std::array<std::string_view, 8> kKeys{
        "author", "article:author", "byl", "dc.creator",
        "dcterms.creator", "twitter:creator", "parsely-author", "sailthru.author",
    };
    for (const auto k : kKeys) {
        if (ascii_iequals(key, k)) return true;
    }
    return false;
}

bool is_meta_date_key(std::string_view key) noexcept {
    static constexpr std::array<std::string_view, 11> kKeys{
        "article:published_time", "og:published_time", "pubdate", "publishdate",
        "publish_date", "date", "dc.date", "dc.date.issued",
        "dcterms.created", "sailthru.date", "parsely-pub-date",
    };
    for (const auto k : kKeys) {
        if (ascii_iequals(key, k)) return true;
    }
    return false;
}

void compute_text_stats(
    std::string_view text,
    std::size_t& char_count,
    std::size_t& cjk_count,
    std::size_t& ascii_words,
    std::size_t& punct_count) noexcept {
    char_count = 0U;
    cjk_count = 0U;
    ascii_words = 0U;
    punct_count = 0U;
    bool in_word = false;

    std::size_t i = 0U;
    while (i < text.size()) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        std::uint32_t cp = b0;
        std::size_t adv = 1U;
        if ((b0 & 0x80U) == 0U) {
            cp = b0;
        } else if ((b0 & 0xE0U) == 0xC0U && i + 1U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU);
            adv = 2U;
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU);
            adv = 3U;
        } else if ((b0 & 0xF8U) == 0xF0U && i + 3U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 12U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 3U]) & 0x3FU);
            adv = 4U;
        }
        i += adv;
        ++char_count;
        if (is_cjk_codepoint(cp)) {
            ++cjk_count;
            in_word = false;
        } else if (cp <= 0x7FU && std::isalnum(static_cast<int>(cp)) != 0) {
            if (!in_word) {
                ++ascii_words;
                in_word = true;
            }
        } else {
            in_word = false;
        }
        if (is_punctuation_codepoint(cp)) {
            ++punct_count;
        }
    }
}

std::size_t count_non_ws_codepoints(std::string_view text) noexcept {
    std::size_t count = 0U;
    std::size_t i = 0U;
    while (i < text.size()) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        std::uint32_t cp = b0;
        std::size_t adv = 1U;
        if ((b0 & 0x80U) == 0U) {
            cp = b0;
        } else if ((b0 & 0xE0U) == 0xC0U && i + 1U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU);
            adv = 2U;
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU);
            adv = 3U;
        } else if ((b0 & 0xF8U) == 0xF0U && i + 3U < text.size()) {
            cp = ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 12U) |
                 ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU)) << 6U) |
                 static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 3U]) & 0x3FU);
            adv = 4U;
        }
        i += adv;
        if (cp > 0x20U) {
            ++count;
        }
    }
    return count;
}

std::string normalize_whitespace(std::string_view input, bool preserve_newlines) {
    std::string out;
    out.reserve(input.size());
    bool prev_space = false;
    for (std::size_t i = 0U; i < input.size(); ++i) {
        const char ch = input[i];
        if (preserve_newlines) {
            if (ch == '\r') {
                out.push_back('\n');
                if (i + 1U < input.size() && input[i + 1U] == '\n') {
                    ++i;
                }
            } else {
                out.push_back(ch);
            }
            continue;
        }
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f') {
            if (!out.empty() && !prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(ch);
            prev_space = false;
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\n' || out.back() == '\t')) {
        out.pop_back();
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '\n' || out.front() == '\t')) {
        out.erase(out.begin());
    }
    return out;
}

std::vector<std::string> tokenize_class_and_id(std::string_view cls, std::string_view id) {
    std::vector<std::string> out;
    auto add_blob = [&](std::string_view blob) {
        std::size_t i = 0U;
        while (i < blob.size() && out.size() < 8U) {
            while (i < blob.size() && std::isspace(static_cast<unsigned char>(blob[i])) != 0) {
                ++i;
            }
            const std::size_t start = i;
            while (i < blob.size() && std::isspace(static_cast<unsigned char>(blob[i])) == 0) {
                ++i;
            }
            if (i > start) {
                const std::string_view raw = blob.substr(start, i - start);
                if (raw.size() >= 2U && raw.size() <= 40U) {
                    std::string low = sentinel::to_lower_ascii(raw);
                    if (std::find(out.begin(), out.end(), low) == out.end()) {
                        out.push_back(std::move(low));
                    }
                }
            }
        }
    };
    add_blob(cls);
    add_blob(id);
    return out;
}

}

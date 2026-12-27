#include "html_cherry_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "html_scan_utils.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

void skip_css_comments_and_ws(std::string_view sv, std::size_t& pos) noexcept {
    while (pos < sv.size()) {
        if (std::isspace(static_cast<unsigned char>(sv[pos])) != 0) {
            ++pos;
            continue;
        }
        if (pos + 1U < sv.size() && sv[pos] == '/' && sv[pos + 1U] == '*') {
            const std::size_t end_cmt = sv.find("*/", pos + 2U);
            pos = (end_cmt == std::string_view::npos) ? sv.size() : (end_cmt + 2U);
            continue;
        }
        break;
    }
}

struct CssDeclView {
    char key_buf[64]{};
    std::size_t key_len{0U};
    char val_buf[128]{};
    std::size_t val_len{0U};
    bool important{false};
    bool valid{false};

    [[nodiscard]] std::string_view key() const noexcept {
        return std::string_view(key_buf, key_len);
    }
    [[nodiscard]] std::string_view val() const noexcept {
        return std::string_view(val_buf, val_len);
    }
};

CssDeclView next_css_declaration(std::string_view style, std::size_t& pos) noexcept {
    CssDeclView decl;
    while (pos < style.size()) {
        skip_css_comments_and_ws(style, pos);
        if (pos >= style.size()) return decl;
        if (style[pos] == ';') {
            ++pos;
            continue;
        }

        decl.key_len = 0U;
        bool saw_colon = false;
        while (pos < style.size()) {
            if (style[pos] == ';') {
                ++pos;
                break;
            }
            if (style[pos] == ':') {
                saw_colon = true;
                ++pos;
                break;
            }
            if (pos + 1U < style.size() && style[pos] == '/' && style[pos + 1U] == '*') {
                const std::size_t ec = style.find("*/", pos + 2U);
                pos = (ec == std::string_view::npos) ? style.size() : (ec + 2U);
                continue;
            }
            const unsigned char uch = static_cast<unsigned char>(style[pos++]);
            if (std::isspace(uch) != 0) continue;
            if (decl.key_len < sizeof(decl.key_buf)) {
                decl.key_buf[decl.key_len++] = static_cast<char>(std::tolower(uch));
            }
        }
        if (!saw_colon) continue;

        decl.val_len = 0U;
        bool prev_space = true;
        bool in_sq = false;
        bool in_dq = false;
        while (pos < style.size()) {
            const char ch = style[pos];
            if (!in_sq && !in_dq) {
                if (ch == ';') {
                    ++pos;
                    break;
                }
                if (ch == '/' && pos + 1U < style.size() && style[pos + 1U] == '*') {
                    const std::size_t ec = style.find("*/", pos + 2U);
                    pos = (ec == std::string_view::npos) ? style.size() : (ec + 2U);
                    continue;
                }
            }
            if (ch == '\'' && !in_dq) in_sq = !in_sq;
            else if (ch == '"' && !in_sq) in_dq = !in_dq;
            ++pos;
            const unsigned char uch = static_cast<unsigned char>(ch);
            if (std::isspace(uch) != 0) {
                if (!prev_space && decl.val_len < sizeof(decl.val_buf)) {
                    decl.val_buf[decl.val_len++] = ' ';
                }
                prev_space = true;
            } else {
                if (decl.val_len < sizeof(decl.val_buf)) {
                    decl.val_buf[decl.val_len++] = static_cast<char>(std::tolower(uch));
                }
                prev_space = false;
            }
        }
        while (decl.val_len > 0U && decl.val_buf[decl.val_len - 1U] == ' ') --decl.val_len;

        decl.important = false;
        const std::string_view v = decl.val();
        if (v.size() >= 10U && v.substr(v.size() - 9U) == "important") {
            std::size_t bang = v.size() - 9U;
            while (bang > 0U && v[bang - 1U] == ' ') --bang;
            if (bang > 0U && v[bang - 1U] == '!') {
                decl.important = true;
                decl.val_len = bang - 1U;
                while (decl.val_len > 0U && decl.val_buf[decl.val_len - 1U] == ' ') --decl.val_len;
            }
        }
        decl.valid = (decl.key_len > 0U && decl.val_len > 0U);
        if (decl.valid) return decl;
    }
    return decl;
}

bool is_css_zero_value(std::string_view val, bool allow_length_units) noexcept {
    if (val.empty()) return false;
    std::size_t i = 0U;
    if (val[i] == '+' || val[i] == '-') ++i;
    bool saw_digit = false;
    bool saw_dot = false;
    while (i < val.size()) {
        const char ch = val[i];
        if (ch >= '0' && ch <= '9') {
            if (ch != '0') return false;
            saw_digit = true;
            ++i;
        } else if (ch == '.' && !saw_dot) {
            saw_dot = true;
            ++i;
        } else {
            break;
        }
    }
    if (!saw_digit) return false;
    const std::string_view unit = val.substr(i);
    if (unit.empty() || unit == "%") return true;
    if (!allow_length_units) return false;
    static constexpr std::array<std::string_view, 9> kUnits{
        "px", "em", "rem", "pt", "ch", "ex", "vh", "vw", "pc",
    };
    for (const auto u : kUnits) {
        if (unit == u) return true;
    }
    return false;
}

bool has_any_token_ci(
    std::string_view raw,
    std::span<const std::string_view> targets) noexcept {
    std::size_t i = 0U;
    while (i < raw.size()) {
        while (i < raw.size() &&
               (std::isspace(static_cast<unsigned char>(raw[i])) != 0 ||
                raw[i] == ',' || raw[i] == ';')) {
            ++i;
        }
        const std::size_t start = i;
        while (i < raw.size() &&
               std::isspace(static_cast<unsigned char>(raw[i])) == 0 &&
               raw[i] != ',' && raw[i] != ';') {
            ++i;
        }
        if (i > start) {
            const std::string_view tok = raw.substr(start, i - start);
            for (const auto t : targets) {
                if (detail::ascii_iequals(tok, t)) return true;
            }
        }
    }
    return false;
}

}

bool is_inline_style_hidden(std::string_view style_attr, bool has_visible_media) noexcept {
    if (style_attr.empty()) return false;
    struct PropState {
        bool hidden{false};
        bool important{false};
    };
    PropState disp;
    PropState vis;
    PropState opac;
    PropState fsize;

    std::size_t pos = 0U;
    while (pos < style_attr.size()) {
        const CssDeclView decl = next_css_declaration(style_attr, pos);
        if (!decl.valid) break;
        const std::string_view key = decl.key();
        const std::string_view val = decl.val();
        if (key == "display") {
            if (decl.important || !disp.important) {
                disp.hidden = (val == "none");
                disp.important = decl.important;
            }
        } else if (key == "visibility") {
            if (decl.important || !vis.important) {
                vis.hidden = (val == "hidden" || val == "collapse");
                vis.important = decl.important;
            }
        } else if (key == "opacity") {
            if (decl.important || !opac.important) {
                opac.hidden = is_css_zero_value(val, false);
                opac.important = decl.important;
            }
        } else if (key == "font-size") {
            if (decl.important || !fsize.important) {
                fsize.hidden = is_css_zero_value(val, true);
                fsize.important = decl.important;
            }
        }
    }
    return disp.hidden || vis.hidden || opac.hidden || (!has_visible_media && fsize.hidden);
}

namespace detail {

CherryStartTag parse_cherry_start_tag(
    std::string_view raw_inner,
    CherryTagAttrs* attrs_out) noexcept {
    CherryStartTag out;
    std::size_t name_end = 0U;
    while (name_end < raw_inner.size() &&
           std::isspace(static_cast<unsigned char>(raw_inner[name_end])) == 0 &&
           raw_inner[name_end] != '/') {
        ++name_end;
    }
    out.raw_name = raw_inner.substr(0U, name_end);
    if (name_end >= raw_inner.size()) return out;
    const std::string_view attr_blob = raw_inner.substr(name_end);
    out.self_closing = parse_start_tag_attrs(
        attr_blob, attrs_out != nullptr ? &attrs_out->base : nullptr);
    if (attrs_out == nullptr) return out;

    std::size_t i = 0U;
    while (i < attr_blob.size()) {
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        if (i >= attr_blob.size()) break;
        if (attr_blob[i] == '/') {
            ++i;
            continue;
        }
        const std::size_t kstart = i;
        while (i < attr_blob.size() && attr_blob[i] != '=' && attr_blob[i] != '/' &&
               std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) {
            ++i;
        }
        const std::string_view key = attr_blob.substr(kstart, i - kstart);
        if (key.empty()) {
            ++i;
            continue;
        }
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        std::string_view val{};
        if (i < attr_blob.size() && attr_blob[i] == '=') {
            ++i;
            while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
            if (i < attr_blob.size() && (attr_blob[i] == '"' || attr_blob[i] == '\'')) {
                const char quote = attr_blob[i++];
                const std::size_t vstart = i;
                while (i < attr_blob.size() && attr_blob[i] != quote) ++i;
                val = attr_blob.substr(vstart, i - vstart);
                if (i < attr_blob.size()) ++i;
            } else {
                const std::size_t vstart = i;
                while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) ++i;
                val = attr_blob.substr(vstart, i - vstart);
            }
        }
        if (ascii_iequals(key, "style")) attrs_out->style = val;
        else if (ascii_iequals(key, "hidden")) {
            attrs_out->has_hidden = true;
            attrs_out->hidden = val;
        } else if (ascii_iequals(key, "aria-hidden")) attrs_out->aria_hidden = val;
        else if (ascii_iequals(key, "aria-modal")) attrs_out->aria_modal = val;
        else if (ascii_iequals(key, "open")) attrs_out->has_open = true;
        else if (ascii_iequals(key, "start")) attrs_out->start = val;
        else if (ascii_iequals(key, "value")) attrs_out->value = val;
        else if (ascii_iequals(key, "colspan")) attrs_out->colspan = val;
        else if (ascii_iequals(key, "rowspan")) attrs_out->rowspan = val;
        else if (ascii_iequals(key, "data-latex")) attrs_out->data_latex = val;
        else if (ascii_iequals(key, "data-tex")) attrs_out->data_tex = val;
        else if (ascii_iequals(key, "alttext")) attrs_out->alttext = val;
        else if (ascii_iequals(key, "display")) attrs_out->display = val;
        else if (ascii_iequals(key, "data-sentinel-math")) attrs_out->data_sentinel_math = val;
    }
    return out;
}

std::string escape_html_text(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 16U);
    for (const char ch : text) {
        switch (ch) {
            case '&': out.append("&amp;"); break;
            case '<': out.append("&lt;"); break;
            case '>': out.append("&gt;"); break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string escape_html_attr(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 16U);
    for (const char ch : text) {
        switch (ch) {
            case '&': out.append("&amp;"); break;
            case '<': out.append("&lt;"); break;
            case '>': out.append("&gt;"); break;
            case '"': out.append("&quot;"); break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string sanitize_html_url(
    std::string_view raw_url,
    std::string_view base_url,
    bool allow_mailto_tel) {
    const std::string decoded = decode_html_entities(sentinel::trim_ascii(raw_url));
    std::string cleaned;
    cleaned.reserve(decoded.size());
    for (const unsigned char uch : decoded) {
        if (uch < 0x20U || uch == 0x7FU) continue;
        cleaned.push_back(static_cast<char>(uch));
    }
    const std::string_view trimmed = sentinel::trim_ascii(cleaned);
    if (trimmed.empty()) return {};

    std::string scheme_probe;
    scheme_probe.reserve(32U);
    bool has_scheme = false;
    for (const unsigned char uch : trimmed) {
        if (uch <= 0x20U) continue;
        if (uch == ':') {
            has_scheme = !scheme_probe.empty();
            break;
        }
        if (uch == '/' || uch == '?' || uch == '#') break;
        if (scheme_probe.size() < 32U) {
            scheme_probe.push_back(static_cast<char>(std::tolower(uch)));
        }
    }

    if (has_scheme) {
        if (scheme_probe == "http" || scheme_probe == "https") return std::string(trimmed);
        if (allow_mailto_tel && (scheme_probe == "mailto" || scheme_probe == "tel")) {
            return std::string(trimmed);
        }
        return {};
    }
    if (trimmed.front() == '#') {
        return allow_mailto_tel ? std::string(trimmed) : std::string{};
    }
    if (!base_url.empty()) {
        const std::string resolved = resolve_html_url(base_url, trimmed);
        if (resolved.empty()) return {};
        if (resolved.size() >= 7U &&
            (ascii_iequals(std::string_view(resolved).substr(0U, 7U), "http://") ||
             (resolved.size() >= 8U &&
              ascii_iequals(std::string_view(resolved).substr(0U, 8U), "https://")))) {
            return resolved;
        }
        return {};
    }
    return std::string(trimmed);
}

bool is_tiny_ui_icon_image(
    const HtmlImage& img,
    std::string_view cls,
    std::string_view id) noexcept {
    if (img.width == 0U || img.height == 0U || img.width > 24U || img.height > 24U) return false;
    if (img.alt.empty()) return true;
    static constexpr std::array<std::string_view, 5> kIconHints{
        "icon", "emoji", "avatar", "badge", "logo",
    };
    for (const auto h : kIconHints) {
        if (contains_ci(cls, h) || contains_ci(id, h) || contains_ci(img.resolved_url, h)) {
            return true;
        }
    }
    return false;
}

bool is_valid_content_image(
    const HtmlImage& img,
    std::string_view cls,
    std::string_view id) noexcept {
    if (img.resolved_url.empty() || img.is_tracker_or_placeholder || img.has_ad_hint) {
        return false;
    }
    return !is_tiny_ui_icon_image(img, cls, id);
}

bool is_allowed_demo_iframe_url(std::string_view resolved_url) noexcept {
    const std::size_t sep = resolved_url.find("://");
    if (sep == std::string_view::npos) return false;
    const std::string_view scheme = resolved_url.substr(0U, sep);
    if (!ascii_iequals(scheme, "http") && !ascii_iequals(scheme, "https")) return false;
    const std::size_t host_start = sep + 3U;
    const std::size_t path_start = resolved_url.find_first_of("/?#", host_start);
    const std::string_view authority = (path_start == std::string_view::npos)
        ? resolved_url.substr(host_start)
        : resolved_url.substr(host_start, path_start - host_start);
    const std::size_t port_sep = authority.find(':');
    const std::string_view host =
        (port_sep == std::string_view::npos) ? authority : authority.substr(0U, port_sep);
    const std::string_view path =
        (path_start == std::string_view::npos) ? std::string_view{} : resolved_url.substr(path_start);

    auto host_matches = [&](std::string_view domain) noexcept {
        if (ascii_iequals(host, domain)) return true;
        return host.size() > domain.size() + 1U &&
               host[host.size() - domain.size() - 1U] == '.' &&
               ascii_iequals(host.substr(host.size() - domain.size()), domain);
    };

    if (host_matches("codepen.io") || host_matches("jsfiddle.net") ||
        host_matches("codesandbox.io") || host_matches("stackblitz.com") ||
        ascii_iequals(host, "player.bilibili.com") ||
        ascii_iequals(host, "player.vimeo.com")) {
        return true;
    }
    return (host_matches("youtube.com") || host_matches("youtube-nocookie.com")) &&
           path.size() >= 7U && ascii_iequals(path.substr(0U, 7U), "/embed/");
}

bool has_demo_box_class(std::string_view cls, std::string_view id) noexcept {
    static constexpr std::array<std::string_view, 9> kDemoTokens{
        "demo", "example", "playground", "live-sample", "code-demo",
        "css-demo", "grid-demo", "flex-demo", "live-demo",
    };
    return has_any_token_ci(cls, kDemoTokens) || has_any_token_ci(id, kDemoTokens);
}

bool has_inline_grid_or_flex_display(std::string_view style_attr) noexcept {
    if (style_attr.empty()) return false;
    bool is_grid_or_flex = false;
    bool disp_important = false;
    std::size_t pos = 0U;
    while (pos < style_attr.size()) {
        const CssDeclView decl = next_css_declaration(style_attr, pos);
        if (!decl.valid) break;
        if (decl.key() == "display" && (decl.important || !disp_important)) {
            const std::string_view v = decl.val();
            is_grid_or_flex =
                (v == "grid" || v == "inline-grid" || v == "flex" || v == "inline-flex");
            disp_important = decl.important;
        }
    }
    return is_grid_or_flex;
}

bool has_admonition_class(std::string_view cls, std::string_view id) noexcept {
    static constexpr std::array<std::string_view, 8> kAdmonition{
        "note", "warning", "tip", "callout", "admonition", "caution", "important", "danger",
    };
    return has_any_token_ci(cls, kAdmonition) || has_any_token_ci(id, kAdmonition);
}

bool is_admonition_callout_tag(std::string_view lower_tag) noexcept {
    return lower_tag == "div" || lower_tag == "aside" || lower_tag == "section";
}

bool is_admonition_callout_candidate(
    std::string_view lower_tag,
    std::string_view cls,
    std::string_view id) noexcept {
    return is_admonition_callout_tag(lower_tag) && has_admonition_class(cls, id);
}

bool is_layout_wrapper_tag(std::string_view tag) noexcept {
    static constexpr std::array<std::string_view, 10> kWrapperTags{
        "article", "main", "nav", "aside", "header", "footer",
        "h1", "h2", "h3", "form",
    };
    for (const auto w : kWrapperTags) {
        if (ascii_iequals(tag, w)) return true;
    }
    return false;
}

bool has_comment_class_hint(std::string_view cls, std::string_view id) noexcept {
    static constexpr std::array<std::string_view, 19> kCommentHints{
        "comment", "comments", "comment-list", "comment-body", "comment-item",
        "comment-form", "comment-section", "commentlist", "disqus", "disqus_thread",
        "utterances", "giscus", "gitalk", "valine", "waline", "twikoo",
        "respond", "replies", "trackback",
    };
    if (has_any_token_ci(cls, kCommentHints) || has_any_token_ci(id, kCommentHints)) return true;
    return contains_ci(cls, "comment") || contains_ci(id, "comment") ||
           contains_ci(cls, "disqus") || contains_ci(id, "disqus");
}

bool is_math_container_tag(std::string_view lower_tag, std::string_view cls) noexcept {
    if (lower_tag == "math" || lower_tag == "mjx-container") return true;
    static constexpr std::array<std::string_view, 4> kMathClasses{
        "katex-display", "katex", "mathjax", "mathjax_display",
    };
    return has_any_token_ci(cls, kMathClasses);
}

bool is_display_math_container(
    std::string_view lower_tag,
    std::string_view cls,
    std::string_view display_attr) noexcept {
    static constexpr std::array<std::string_view, 2> kDisplayMathClasses{
        "katex-display", "mathjax_display",
    };
    if (has_any_token_ci(cls, kDisplayMathClasses)) return true;
    const std::string_view d = sentinel::trim_ascii(display_attr);
    if (lower_tag == "math" && ascii_iequals(d, "block")) return true;
    if (lower_tag == "mjx-container" && (ascii_iequals(d, "true") || ascii_iequals(d, "block"))) {
        return true;
    }
    return false;
}

bool is_permalink_only_text(std::string_view text) noexcept {
    std::size_t i = 0U;
    while (i < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (std::isspace(ch) != 0 || ch == '#') {
            ++i;
            continue;
        }
        if (i + 1U < text.size() && ch == 0xC2U &&
            (static_cast<unsigned char>(text[i + 1U]) == 0xB6U ||
             static_cast<unsigned char>(text[i + 1U]) == 0xA7U)) {
            i += 2U;
            continue;
        }
        if (i + 3U < text.size() && ch == 0xF0U &&
            static_cast<unsigned char>(text[i + 1U]) == 0x9FU &&
            static_cast<unsigned char>(text[i + 2U]) == 0x94U &&
            static_cast<unsigned char>(text[i + 3U]) == 0x97U) {
            i += 4U;
            continue;
        }
        return false;
    }
    return true;
}

bool is_element_hidden(
    std::string_view lower_tag,
    const CherryTagAttrs& attrs,
    bool in_article_or_main,
    bool has_visible_media) noexcept {
    if (attrs.has_hidden && !ascii_iequals(sentinel::trim_ascii(attrs.hidden), "false")) return true;
    if (ascii_iequals(sentinel::trim_ascii(attrs.aria_hidden), "true")) return true;
    if (is_inline_style_hidden(attrs.style, has_visible_media)) return true;
    if (lower_tag == "dialog" && !attrs.has_open) return true;
    if (!in_article_or_main &&
        (ascii_iequals(sentinel::trim_ascii(attrs.aria_modal), "true") ||
         ascii_iequals(sentinel::trim_ascii(attrs.base.role), "dialog"))) {
        return true;
    }
    return false;
}

bool is_math_element_hidden(const CherryTagAttrs& attrs) noexcept {
    if (attrs.has_hidden && !ascii_iequals(sentinel::trim_ascii(attrs.hidden), "false")) {
        return true;
    }
    return is_inline_style_hidden(attrs.style, false);
}

bool try_skip_hidden_or_dropped_tag(
    std::string_view frag,
    std::string_view raw_inner,
    bool in_article_or_main,
    std::size_t& pos) {
    CherryTagAttrs attrs;
    const CherryStartTag st = parse_cherry_start_tag(raw_inner, &attrs);
    const std::string tag = sentinel::to_lower_ascii(st.raw_name);
    if (tag.empty()) return false;
    if (tag == "script" || tag == "style") {
        const std::size_t cp = find_closing_raw_tag(frag, pos, tag);
        const std::size_t cgt = (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
        pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
        return true;
    }
    const bool self_closing =
        is_void_tag(tag) || (st.self_closing && !is_non_self_closing_html_tag(tag));
    const bool dropped = is_cherry_dropped_subtree_tag(tag) || tag == "iframe";
    const bool is_math = is_math_container_tag(tag, attrs.base.cls);
    const bool is_media = (tag == "img" || tag == "picture" || tag == "figure");
    const bool hidden = dropped || (is_math
        ? is_math_element_hidden(attrs)
        : is_element_hidden(tag, attrs, in_article_or_main, is_media));
    if (!hidden) return false;
    if (!self_closing) {
        const std::size_t close_end = skip_nested_element(frag, pos, tag);
        if (!dropped && !is_math &&
            !is_element_hidden(tag, attrs, in_article_or_main, true) &&
            fragment_contains_media_tag(frag.substr(pos, close_end - pos))) {
            return false;
        }
        pos = close_end;
    }
    return true;
}

std::size_t find_inner_end_before_close(
    std::string_view html,
    std::size_t inner_start,
    std::size_t close_end) noexcept {
    if (close_end <= inner_start) return inner_start;
    const std::size_t lt = html.rfind("</", close_end - 1U);
    if (lt != std::string_view::npos && lt >= inner_start) return lt;
    return close_end;
}

std::string extract_math_text_filtered(std::string_view frag, bool skip_aria_hidden) {
    static constexpr std::array<std::string_view, 4> kSkipMathClasses{
        "katex-html", "mjx-assistive-mml", "mjx_assistive_mathml", "mathjax_preview",
    };
    static constexpr std::array<std::string_view, 2> kSkipVisualOnly{
        "katex-html", "mathjax_preview",
    };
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
            CherryTagAttrs attrs;
            const CherryStartTag st = parse_cherry_start_tag(inner, &attrs);
            const std::string t = sentinel::to_lower_ascii(st.raw_name);
            if (t == "script" || t == "style") {
                const std::size_t cp = find_closing_raw_tag(frag, pos, t);
                const std::size_t cgt =
                    (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
                pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
            } else if (!st.self_closing &&
                       (t == "annotation" || is_math_element_hidden(attrs) ||
                        (skip_aria_hidden
                             ? (t == "mjx-assistive-mml" ||
                                has_any_token_ci(attrs.base.cls, kSkipMathClasses) ||
                                ascii_iequals(sentinel::trim_ascii(attrs.aria_hidden), "true"))
                             : has_any_token_ci(attrs.base.cls, kSkipVisualOnly)))) {
                pos = skip_nested_element(frag, pos, t);
            } else if (t == "br") {
                out.push_back(' ');
            }
        }
    }
    return normalize_whitespace(out, false);
}

std::string find_semantic_mathml_fallback(std::string_view frag) {
    static constexpr std::array<std::string_view, 2> kSkipVisual{
        "katex-html", "mathjax_preview",
    };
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
        const std::string_view inner = frag.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (inner.empty() || inner[0] == '/' || inner[0] == '!' || inner[0] == '?') continue;
        CherryTagAttrs attrs;
        const CherryStartTag st = parse_cherry_start_tag(inner, &attrs);
        const std::string t = sentinel::to_lower_ascii(st.raw_name);
        if (t == "script" || t == "style") {
            const std::size_t cp = find_closing_raw_tag(frag, pos, t);
            const std::size_t cgt =
                (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
            continue;
        }
        if (!st.self_closing &&
            (has_any_token_ci(attrs.base.cls, kSkipVisual) || is_math_element_hidden(attrs))) {
            pos = skip_nested_element(frag, pos, t);
            continue;
        }
        if (t == "math" && !st.self_closing) {
            const std::size_t close_end = skip_nested_element(frag, pos, "math");
            const std::size_t inner_end = find_inner_end_before_close(frag, pos, close_end);
            const std::string text =
                extract_math_text_filtered(frag.substr(pos, inner_end - pos), false);
            if (!text.empty()) return text;
            pos = close_end;
        }
    }
    return {};
}

std::string strip_math_fallback_text(std::string_view frag) {
    const std::string semantic = find_semantic_mathml_fallback(frag);
    if (!semantic.empty()) return semantic;
    return extract_math_text_filtered(frag, true);
}

std::string extract_math_tex(
    std::string_view frag,
    std::string_view attr_alttext,
    std::string_view attr_data_latex,
    std::string_view attr_data_tex,
    std::string_view attr_display,
    bool& is_display_out) {
    if (ascii_iequals(sentinel::trim_ascii(attr_display), "block") ||
        ascii_iequals(sentinel::trim_ascii(attr_display), "true")) {
        is_display_out = true;
    }
    if (!attr_data_latex.empty()) {
        const std::string t = normalize_whitespace(decode_html_entities(attr_data_latex), true);
        if (!t.empty()) return t;
    }
    if (!attr_data_tex.empty()) {
        const std::string t = normalize_whitespace(decode_html_entities(attr_data_tex), true);
        if (!t.empty()) return t;
    }

    std::size_t pos = 0U;
    std::string fallback_alttext =
        normalize_whitespace(decode_html_entities(attr_alttext), true);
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
        const std::string_view raw_inner = frag.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty() || raw_inner[0] == '/' || raw_inner[0] == '!' || raw_inner[0] == '?') {
            continue;
        }
        CherryTagAttrs attrs;
        const CherryStartTag st = parse_cherry_start_tag(raw_inner, &attrs);
        const std::string tname = sentinel::to_lower_ascii(st.raw_name);
        if (is_math_element_hidden(attrs)) {
            if (!st.self_closing) pos = skip_nested_element(frag, pos, tname);
            continue;
        }
        if (is_math_container_tag(tname, attrs.base.cls)) {
            if (is_display_math_container(tname, attrs.base.cls, attrs.display)) {
                is_display_out = true;
            }
            if (!attrs.data_latex.empty()) {
                const std::string t =
                    normalize_whitespace(decode_html_entities(attrs.data_latex), true);
                if (!t.empty()) return t;
            }
            if (!attrs.data_tex.empty()) {
                const std::string t =
                    normalize_whitespace(decode_html_entities(attrs.data_tex), true);
                if (!t.empty()) return t;
            }
            if (fallback_alttext.empty() && !attrs.alttext.empty()) {
                fallback_alttext =
                    normalize_whitespace(decode_html_entities(attrs.alttext), true);
            }
        } else if (tname == "annotation" && !st.self_closing) {
            const std::size_t close_end = skip_nested_element(frag, pos, "annotation");
            const std::size_t inner_end = find_inner_end_before_close(frag, pos, close_end);
            const std::string_view enc = sentinel::trim_ascii(attrs.base.encoding);
            if (ascii_iequals(enc, "application/x-tex") ||
                ascii_iequals(enc, "application/x-latex") ||
                ascii_iequals(enc, "tex") || ascii_iequals(enc, "latex")) {
                const std::string tex =
                    normalize_whitespace(decode_html_entities(frag.substr(pos, inner_end - pos)), true);
                if (!tex.empty()) return tex;
            }
            pos = close_end;
        }
    }

    if (!fallback_alttext.empty()) return fallback_alttext;
    return strip_math_fallback_text(frag);
}

}

}

#include "sentinel/html/html_table_code.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include "html_scan_utils.hpp"
#include "sentinel/html/html_parser.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

std::string sanitize_lang_token(std::string_view raw) {
    const std::string_view trimmed = sentinel::trim_ascii(raw);
    std::string out;
    out.reserve(std::min<std::size_t>(trimmed.size(), 32U));
    for (const char ch : trimmed) {
        if (ch == ';' || ch == ',' || std::isspace(static_cast<unsigned char>(ch)) != 0) {
            break;
        }
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) != 0 || ch == '+' || ch == '#' || ch == '-' || ch == '_' || ch == '.') {
            out.push_back(static_cast<char>(std::tolower(uch)));
            if (out.size() >= 32U) {
                break;
            }
        }
    }
    static constexpr std::array<std::string_view, 18> kIgnored{
        "hljs", "code", "pre", "highlight", "prettyprint", "line-numbers", "notranslate",
        "copy", "copyable", "block", "wrap", "overflow", "scroll", "dark", "light",
        "prism", "shiki", "sourcecode",
    };
    for (const auto ig : kIgnored) {
        if (out == ig) {
            return {};
        }
    }
    return out;
}

bool is_line_wrapper_span(std::string_view cls) noexcept {
    std::size_t i = 0U;
    while (i < cls.size()) {
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])) != 0) ++i;
        const std::size_t start = i;
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])) == 0) ++i;
        if (i > start) {
            const std::string tok = sentinel::to_lower_ascii(cls.substr(start, i - start));
            if (tok == "line" || tok == "ec-line" || tok == "code-line" || tok == "cl" ||
                tok == "hljs-line" || tok == "view-line") {
                return true;
            }
        }
    }
    return false;
}

std::string normalize_code_newlines(std::string_view raw) {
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
    return out;
}

std::string extract_code_fragment(
    std::string_view frag,
    std::string& lang_out,
    bool preserve_edge_blank_lines) {
    struct OpenCodeTag {
        std::string tag{};
        bool is_line_wrapper{false};
        std::size_t start_buf_len{0U};
    };

    std::string buf;
    buf.reserve(frag.size());
    std::size_t pos = 0U;
    std::vector<OpenCodeTag> tag_stack;
    bool pending_line_break = false;

    auto append_code_text = [&](std::string_view text) {
        if (text.empty()) return;
        const std::string norm = normalize_code_newlines(text);
        if (pending_line_break) {
            if (!norm.empty() && norm[0] == '\n') {
                pending_line_break = false;
            } else {
                buf.push_back('\n');
                pending_line_break = false;
            }
        }
        buf.append(norm);
    };

    while (pos < frag.size()) {
        const std::size_t lt = frag.find('<', pos);
        const std::size_t end = (lt == std::string_view::npos) ? frag.size() : lt;
        if (end > pos) {
            append_code_text(decode_html_entities(frag.substr(pos, end - pos)));
        }
        if (lt == std::string_view::npos || lt + 1U >= frag.size()) {
            break;
        }
        if (frag.substr(lt, 4U) == "<!--") {
            const std::size_t ec = frag.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? frag.size() : (ec + 3U);
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(frag[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            append_code_text("<");
            pos = lt + 1U;
            continue;
        }
        const std::size_t gt = detail::find_tag_end(frag, lt + 1U);
        if (gt == std::string_view::npos) {
            break;
        }
        const std::string_view raw_inner = frag.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty() || raw_inner[0] == '!' || raw_inner[0] == '?') {
            continue;
        }
        if (raw_inner[0] == '/') {
            const std::string_view close_inner = sentinel::trim_ascii(raw_inner.substr(1U));
            std::size_t ne = 0U;
            while (ne < close_inner.size() &&
                   std::isspace(static_cast<unsigned char>(close_inner[ne])) == 0 &&
                   close_inner[ne] != '/') {
                ++ne;
            }
            const std::string tag = sentinel::to_lower_ascii(close_inner.substr(0U, ne));
            for (std::size_t idx = tag_stack.size(); idx > 0U; --idx) {
                if (tag_stack[idx - 1U].tag == tag) {
                    bool closed_line = false;
                    bool line_already_ended_nl = false;
                    while (tag_stack.size() >= idx) {
                        const auto popped = std::move(tag_stack.back());
                        tag_stack.pop_back();
                        if (popped.is_line_wrapper) {
                            closed_line = true;
                            if (buf.size() > popped.start_buf_len && buf.back() == '\n') {
                                line_already_ended_nl = true;
                            }
                        }
                    }
                    if (closed_line && !line_already_ended_nl) {
                        pending_line_break = true;
                    }
                    break;
                }
            }
            continue;
        }
        const detail::SubTagInfo st = detail::parse_sub_start_tag(raw_inner);
        const std::string tag = sentinel::to_lower_ascii(st.raw_name);
        if (tag == "script" || tag == "style") {
            const std::size_t cp = detail::find_closing_raw_tag(frag, pos, tag);
            const std::size_t cgt = (cp < frag.size()) ? frag.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? frag.size() : (cgt + 1U);
            continue;
        }
        if (lang_out.empty() && (tag == "code" || tag == "pre" || tag == "div" || tag == "span")) {
            lang_out = detect_code_language(st.cls, st.data_lang, st.data_language);
        }
        if (!st.self_closing && detail::is_gutter_class(st.cls) &&
            (tag == "span" || tag == "div" || tag == "td" || tag == "ol")) {
            pos = detail::skip_nested_element(frag, pos, tag);
            continue;
        }
        if (tag == "br") {
            pending_line_break = false;
            buf.push_back('\n');
            continue;
        }
        if (!st.self_closing && !detail::is_void_tag(tag)) {
            const bool is_wrapper =
                (tag == "div" || tag == "li" || tag == "p" || tag == "tr" ||
                 (tag == "span" && is_line_wrapper_span(st.cls)));
            if (is_wrapper && pending_line_break) {
                buf.push_back('\n');
                pending_line_break = false;
            }
            tag_stack.push_back(OpenCodeTag{tag, is_wrapper, buf.size()});
        }
    }
    const std::string trimmed = detail::trim_code_blank_lines(buf);
    if (trimmed.empty()) return {};
    return preserve_edge_blank_lines ? buf : trimmed;
}

}

std::string detect_code_language(
    std::string_view cls,
    std::string_view data_lang,
    std::string_view data_language) {
    if (!data_lang.empty()) {
        std::string tok = sanitize_lang_token(data_lang);
        if (!tok.empty()) return tok;
    }
    if (!data_language.empty()) {
        std::string tok = sanitize_lang_token(data_language);
        if (!tok.empty()) return tok;
    }
    if (cls.empty()) {
        return {};
    }
    std::vector<std::string_view> tokens;
    std::size_t i = 0U;
    while (i < cls.size()) {
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])) != 0) ++i;
        const std::size_t start = i;
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])) == 0) ++i;
        if (i > start) tokens.push_back(cls.substr(start, i - start));
    }

    static constexpr std::array<std::string_view, 5> kPrefixes{
        "language-", "lang-", "highlight-source-", "sourcecode-", "brush:",
    };
    bool saw_hljs = false;
    for (std::size_t idx = 0U; idx < tokens.size(); ++idx) {
        const std::string low = sentinel::to_lower_ascii(tokens[idx]);
        if (low == "hljs") {
            saw_hljs = true;
            continue;
        }
        if (low == "brush:" && idx + 1U < tokens.size()) {
            std::string tok = sanitize_lang_token(tokens[idx + 1U]);
            if (!tok.empty()) return tok;
        }
        for (const auto pref : kPrefixes) {
            if (low.size() > pref.size() && low.compare(0U, pref.size(), pref) == 0) {
                std::string tok = sanitize_lang_token(std::string_view(low).substr(pref.size()));
                if (!tok.empty()) return tok;
            }
        }
    }
    if (saw_hljs) {
        for (const auto raw_tok : tokens) {
            std::string tok = sanitize_lang_token(raw_tok);
            if (!tok.empty()) return tok;
        }
    }
    return {};
}

std::string format_inline_code_span(std::string_view code_text) {
    if (code_text.empty()) return {};
    std::size_t max_ticks = 0U;
    std::size_t cur_ticks = 0U;
    for (const char ch : code_text) {
        if (ch == '`') {
            ++cur_ticks;
            max_ticks = std::max(max_ticks, cur_ticks);
        } else {
            cur_ticks = 0U;
        }
    }
    const std::string fence(max_ticks + 1U, '`');
    const bool needs_pad = (code_text.front() == '`' || code_text.back() == '`' ||
                            (code_text.front() == ' ' && code_text.back() == ' ' &&
                             code_text.find_first_not_of(' ') != std::string_view::npos));
    std::string out;
    out.reserve(code_text.size() + 2U * fence.size() + 2U);
    out.append(fence);
    if (needs_pad) out.push_back(' ');
    out.append(code_text);
    if (needs_pad) out.push_back(' ');
    out.append(fence);
    return out;
}

std::string make_code_fence(std::string_view code_text, std::string_view language) {
    std::size_t max_ticks = 0U;
    std::size_t cur_ticks = 0U;
    for (const char ch : code_text) {
        if (ch == '`') {
            ++cur_ticks;
            max_ticks = std::max(max_ticks, cur_ticks);
        } else {
            cur_ticks = 0U;
        }
    }
    const std::size_t fence_len = std::max<std::size_t>(3U, max_ticks + 1U);
    const std::string fence(fence_len, '`');
    std::string out;
    out.reserve(code_text.size() + language.size() + 2U * fence_len + 4U);
    out.append(fence);
    out.append(language);
    out.push_back('\n');
    out.append(code_text);
    if (!code_text.empty() && code_text.back() != '\n') out.push_back('\n');
    out.append(fence);
    out.push_back('\n');
    return out;
}

ExtractedPreResult parse_pre_subtree(
    std::string_view html,
    std::size_t after_open_gt,
    std::string_view pre_cls,
    std::string_view pre_data_lang,
    std::string_view pre_data_language,
    std::string_view parent_cls,
    bool preserve_edge_blank_lines) {
    ExtractedPreResult res;
    res.code_language = detect_code_language(pre_cls, pre_data_lang, pre_data_language);

    std::size_t pos = after_open_gt;
    std::size_t depth = 1U;
    std::size_t inner_end = html.size();
    while (pos < html.size() && depth > 0U) {
        const std::size_t lt = html.find('<', pos);
        if (lt == std::string_view::npos || lt + 1U >= html.size()) {
            inner_end = html.size();
            pos = html.size();
            break;
        }
        if (html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = html.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? html.size() : (ec + 3U);
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(html[lt + 1U]);
        if (nxt == '/') {
            const std::size_t gt = detail::find_tag_end(html, lt + 1U);
            if (gt == std::string_view::npos) {
                inner_end = lt;
                pos = html.size();
                break;
            }
            const std::string_view inner = sentinel::trim_ascii(html.substr(lt + 2U, gt - lt - 2U));
            std::size_t ne = 0U;
            while (ne < inner.size() &&
                   std::isspace(static_cast<unsigned char>(inner[ne])) == 0 &&
                   inner[ne] != '/') {
                ++ne;
            }
            if (detail::ascii_iequals(inner.substr(0U, ne), "pre")) {
                --depth;
                if (depth == 0U) {
                    inner_end = lt;
                    pos = gt + 1U;
                    break;
                }
            }
            pos = gt + 1U;
            continue;
        }
        if (std::isalpha(nxt) != 0) {
            const std::size_t gt = detail::find_tag_end(html, lt + 1U);
            if (gt == std::string_view::npos) {
                inner_end = html.size();
                pos = html.size();
                break;
            }
            const detail::SubTagInfo st = detail::parse_sub_start_tag(html.substr(lt + 1U, gt - lt - 1U));
            pos = gt + 1U;
            if (detail::ascii_iequals(st.raw_name, "script") ||
                detail::ascii_iequals(st.raw_name, "style")) {
                const std::size_t cp = detail::find_closing_raw_tag(html, pos, st.raw_name);
                const std::size_t cgt = (cp < html.size()) ? html.find('>', cp) : std::string_view::npos;
                pos = (cgt == std::string_view::npos) ? html.size() : (cgt + 1U);
            } else if (!st.self_closing && detail::ascii_iequals(st.raw_name, "pre")) {
                ++depth;
            }
            continue;
        }
        pos = lt + 1U;
    }

    res.end_pos = std::min(pos, html.size());
    const std::string_view inner_html = html.substr(after_open_gt, inner_end - after_open_gt);
    res.code_text = extract_code_fragment(inner_html, res.code_language, preserve_edge_blank_lines);
    if (res.code_language.empty() && !parent_cls.empty()) {
        res.code_language = detect_code_language(parent_cls, {}, {});
    }
    return res;
}

}

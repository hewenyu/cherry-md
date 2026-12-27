#include "sentinel/html/html_trace.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "html_scan_utils.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

constexpr std::size_t kMaxSnapshotNsDepth = 512U;

bool is_dangerous_url_value(std::string_view raw) noexcept {
    const std::string decoded = decode_html_entities(raw);
    std::string compact;
    compact.reserve(decoded.size());
    for (const unsigned char ch : decoded) {
        if (ch > 0x20U && ch != 0x7FU) {
            compact.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return compact.starts_with("javascript:") ||
           compact.starts_with("vbscript:") ||
           compact.starts_with("data:text/html");
}

bool is_url_attr_name(std::string_view lower_key) noexcept {
    return lower_key == "href" || lower_key == "src" || lower_key == "action" ||
           lower_key == "formaction" || lower_key == "xlink:href" || lower_key == "poster";
}

bool next_tag_attr(
    std::string_view attr_blob,
    std::size_t& i,
    std::string_view& key,
    bool& has_val,
    std::string_view& val,
    bool& trailing_slash) noexcept {
    while (i < attr_blob.size()) {
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        if (i >= attr_blob.size()) return false;
        if (attr_blob[i] == '/') {
            ++i;
            if (i == attr_blob.size()) {
                trailing_slash = true;
                return false;
            }
            continue;
        }
        const std::size_t ks = i;
        while (i < attr_blob.size() && attr_blob[i] != '=' && attr_blob[i] != '/' &&
               std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) {
            ++i;
        }
        key = attr_blob.substr(ks, i - ks);
        if (key.empty()) {
            ++i;
            continue;
        }
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        has_val = false;
        val = {};
        if (i < attr_blob.size() && attr_blob[i] == '=') {
            has_val = true;
            ++i;
            while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
            if (i < attr_blob.size() && (attr_blob[i] == '"' || attr_blob[i] == '\'')) {
                const char q = attr_blob[i++];
                const std::size_t vs = i;
                while (i < attr_blob.size() && attr_blob[i] != q) ++i;
                val = attr_blob.substr(vs, i - vs);
                if (i < attr_blob.size()) ++i;
            } else {
                const std::size_t vs = i;
                while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) ++i;
                val = attr_blob.substr(vs, i - vs);
            }
        }
        return true;
    }
    return false;
}

bool is_meta_blocked(std::string_view attr_blob) noexcept {
    std::size_t i = 0U;
    std::string_view key{};
    std::string_view val{};
    bool has_val = false;
    bool trailing_slash = false;
    while (next_tag_attr(attr_blob, i, key, has_val, val, trailing_slash)) {
        if (detail::ascii_iequals(key, "http-equiv")) {
            if (detail::contains_ci(val, "content-security-policy") ||
                detail::ascii_iequals(sentinel::trim_ascii(val), "refresh")) {
                return true;
            }
        }
    }
    return false;
}

std::string sanitize_tag_attrs(std::string_view attr_blob, bool& self_closing) {
    self_closing = false;
    std::string out;
    out.reserve(attr_blob.size());
    std::size_t i = 0U;
    std::string_view key{};
    std::string_view val{};
    bool has_val = false;
    while (next_tag_attr(attr_blob, i, key, has_val, val, self_closing)) {
        const std::string low_key = sentinel::to_lower_ascii(key);
        if ((low_key.size() >= 3U && low_key[0] == 'o' && low_key[1] == 'n' &&
             std::isalpha(static_cast<unsigned char>(low_key[2])) != 0) ||
            low_key == "srcdoc" ||
            low_key == "autoplay" ||
            low_key.starts_with("data-sentinel-")) {
            continue;
        }
        out.push_back(' ');
        out.append(key);
        if (has_val) {
            out.append("=\"");
            if (is_url_attr_name(low_key) && is_dangerous_url_value(val)) {
                out.append("#blocked");
            } else {
                for (const char ch : val) {
                    if (ch == '"') out.append("&quot;");
                    else out.push_back(ch);
                }
            }
            out.push_back('"');
        }
    }
    return out;
}

std::string build_head_injection(std::string_view effective_base_url) {
    std::string inj;
    const std::string_view trimmed = sentinel::trim_ascii(effective_base_url);
    if ((trimmed.size() >= 7U && detail::ascii_iequals(trimmed.substr(0U, 7U), "http://")) ||
        (trimmed.size() >= 8U && detail::ascii_iequals(trimmed.substr(0U, 8U), "https://"))) {
        inj.append("<base href=\"");
        inj.append(html_escape_attr(trimmed));
        inj.append("\">");
    }
    inj.append(
        "<style data-sentinel-xray-css=\"1\">"
        "html[data-sentinel-xray=\"1\"] [data-sentinel-status=\"kept\"]{"
        "outline:2px solid rgba(16,185,129,0.88) !important;"
        "background-color:rgba(16,185,129,0.09) !important;"
        "border-radius:3px !important;position:relative !important;}"
        "html[data-sentinel-xray=\"1\"] [data-sentinel-status=\"pruned\"]{"
        "outline:2px dashed rgba(239,68,68,0.88) !important;"
        "background-color:rgba(239,68,68,0.11) !important;"
        "opacity:0.44 !important;border-radius:3px !important;position:relative !important;}"
        "html[data-sentinel-xray=\"1\"] [data-sentinel-status]:hover::after{"
        "content:attr(data-sentinel-badge);position:absolute;top:-22px;left:0;"
        "z-index:2147483647;padding:2px 7px;border-radius:4px;"
        "font:600 11px/1.35 system-ui,-apple-system,sans-serif;white-space:nowrap;"
        "pointer-events:none;color:#ffffff;box-shadow:0 2px 8px rgba(0,0,0,0.28);}"
        "html[data-sentinel-xray=\"1\"] [data-sentinel-status=\"kept\"]:hover::after{background:#059669;}"
        "html[data-sentinel-xray=\"1\"] [data-sentinel-status=\"pruned\"]:hover::after{background:#dc2626;}"
        "[data-sentinel-focus=\"1\"]{"
        "outline:3px solid #2563eb !important;"
        "box-shadow:0 0 0 6px rgba(37,99,235,0.28) !important;"
        "opacity:1 !important;scroll-margin-top:48px !important;}"
        "</style>");
    return inj;
}

std::size_t scan_tag_name_end(std::string_view s) noexcept {
    std::size_t ne = 0U;
    while (ne < s.size() && std::isspace(static_cast<unsigned char>(s[ne])) == 0 && s[ne] != '/') {
        ++ne;
    }
    return ne;
}

std::string extract_lower_tag_name(std::string_view s) {
    return sentinel::to_lower_ascii(s.substr(0U, scan_tag_name_end(s)));
}

bool is_non_annotatable_tag(std::string_view lower_tag) noexcept {
    static constexpr std::array<std::string_view, 12> kSkip{
        "html", "head", "body", "meta", "link", "style", "title", "base",
        "br", "hr", "col", "source",
    };
    return std::find(kSkip.begin(), kSkip.end(), lower_tag) != kSkip.end();
}

bool is_annotatable_opening_tag_at(std::string_view raw_html, std::size_t lt) noexcept {
    if (lt + 1U >= raw_html.size() || raw_html[lt] != '<') return false;
    if (std::isalpha(static_cast<unsigned char>(raw_html[lt + 1U])) == 0) return false;
    const std::size_t gt = detail::find_tag_end(raw_html, lt + 1U);
    if (gt == std::string_view::npos) return false;
    const std::string tag = extract_lower_tag_name(raw_html.substr(lt + 1U, gt - lt - 1U));
    if (tag.empty() || tag == "script" || tag == "noscript" || tag == "iframe" ||
        tag == "object" || tag == "embed" || tag == "applet" || is_non_annotatable_tag(tag)) {
        return false;
    }
    return true;
}

bool stack_contains_html_tag(
    const std::vector<detail::ForeignStackEntry>& stack,
    std::string_view target) noexcept {
    for (const auto& entry : stack) {
        if (entry.own_ns == detail::ForeignNs::Html && entry.tag == target) return true;
    }
    return false;
}

bool top_is_html_tag(
    const std::vector<detail::ForeignStackEntry>& stack,
    std::string_view target) noexcept {
    return !stack.empty() &&
           stack.back().own_ns == detail::ForeignNs::Html &&
           stack.back().tag == target;
}

bool stack_has_foreign_ancestor(const std::vector<detail::ForeignStackEntry>& stack) noexcept {
    for (const auto& entry : stack) {
        if (entry.own_ns != detail::ForeignNs::Html) return true;
    }
    return false;
}

bool is_allowed_conditional_void_tag(
    std::string_view tag,
    const std::vector<detail::ForeignStackEntry>& stack,
    bool& handled) noexcept {
    if (tag == "area") {
        handled = true;
        return stack_contains_html_tag(stack, "map");
    }
    if (tag == "source") {
        handled = true;
        return top_is_html_tag(stack, "picture") ||
               top_is_html_tag(stack, "audio") ||
               top_is_html_tag(stack, "video");
    }
    if (tag == "track") {
        handled = true;
        return top_is_html_tag(stack, "audio") || top_is_html_tag(stack, "video");
    }
    handled = false;
    return false;
}

bool apply_conditional_inline_tag(
    std::string_view tag,
    std::vector<detail::ForeignStackEntry>& stack,
    bool& handled) noexcept {
    if (tag == "option") {
        handled = true;
        if (top_is_html_tag(stack, "option")) stack.pop_back();
        return top_is_html_tag(stack, "select") ||
               top_is_html_tag(stack, "datalist") ||
               top_is_html_tag(stack, "optgroup");
    }
    if (tag == "optgroup") {
        handled = true;
        if (top_is_html_tag(stack, "option")) stack.pop_back();
        if (top_is_html_tag(stack, "optgroup")) stack.pop_back();
        return top_is_html_tag(stack, "select");
    }
    if (tag == "rb" || tag == "rtc") {
        handled = true;
        if (top_is_html_tag(stack, "rb") ||
            top_is_html_tag(stack, "rt") ||
            top_is_html_tag(stack, "rp")) {
            stack.pop_back();
        }
        if (top_is_html_tag(stack, "rtc")) stack.pop_back();
        return top_is_html_tag(stack, "ruby");
    }
    if (tag == "rt" || tag == "rp") {
        handled = true;
        if (top_is_html_tag(stack, "rb") ||
            top_is_html_tag(stack, "rt") ||
            top_is_html_tag(stack, "rp")) {
            stack.pop_back();
        }
        return top_is_html_tag(stack, "ruby") || top_is_html_tag(stack, "rtc");
    }
    handled = false;
    return false;
}

bool try_pop_closing_tag(
    std::vector<detail::ForeignStackEntry>& stack,
    std::string_view after_slash) {
    const std::string tag = extract_lower_tag_name(sentinel::trim_ascii(after_slash));
    const detail::ForeignNs cur_ns =
        stack.empty() ? detail::ForeignNs::Html : stack.back().child_ns;
    if (cur_ns == detail::ForeignNs::Html) {
        if (tag == "optgroup") {
            if (top_is_html_tag(stack, "option")) stack.pop_back();
        } else if (tag == "select") {
            if (top_is_html_tag(stack, "option")) stack.pop_back();
            if (top_is_html_tag(stack, "optgroup")) stack.pop_back();
        } else if (tag == "datalist") {
            if (top_is_html_tag(stack, "option")) stack.pop_back();
        } else if (tag == "rtc") {
            if (top_is_html_tag(stack, "rt") || top_is_html_tag(stack, "rp")) stack.pop_back();
        } else if (tag == "ruby") {
            if (top_is_html_tag(stack, "rb") ||
                top_is_html_tag(stack, "rt") ||
                top_is_html_tag(stack, "rp")) {
                stack.pop_back();
            }
            if (top_is_html_tag(stack, "rtc")) stack.pop_back();
        }
    }
    if (stack.empty() || stack.back().tag != tag) return false;
    stack.pop_back();
    return true;
}

std::size_t compute_safe_inline_span_end(
    std::string_view raw_html,
    std::size_t span_start,
    std::size_t span_limit) {
    const std::size_t limit = std::min(span_limit, raw_html.size());
    if (span_start >= limit) return span_start;

    std::vector<detail::ForeignStackEntry> inline_stack;
    std::size_t last_balanced = span_start;
    std::size_t p = span_start;
    while (p < limit) {
        const std::size_t lt = raw_html.find('<', p);
        const std::size_t text_end = (lt == std::string_view::npos || lt > limit) ? limit : lt;
        if (text_end > p) {
            p = text_end;
            if (inline_stack.empty()) last_balanced = p;
        }
        if (p >= limit || lt == std::string_view::npos) break;
        if (lt + 1U >= limit) {
            p = limit;
            if (inline_stack.empty()) last_balanced = p;
            break;
        }
        if (raw_html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = raw_html.find("-->", lt + 4U);
            if (ec == std::string_view::npos || ec + 3U > limit) break;
            p = ec + 3U;
            if (inline_stack.empty()) last_balanced = p;
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(raw_html[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            p = lt + 1U;
            if (inline_stack.empty()) last_balanced = p;
            continue;
        }
        if (nxt == '!' || nxt == '?') break;
        const std::size_t gt = detail::find_tag_end(raw_html, lt + 1U);
        if (gt == std::string_view::npos || gt + 1U > limit) break;
        const std::string_view raw_inner = raw_html.substr(lt + 1U, gt - lt - 1U);
        if (raw_inner.empty()) break;
        if (raw_inner[0] == '/') {
            if (!try_pop_closing_tag(inline_stack, raw_inner.substr(1U))) break;
            p = gt + 1U;
            if (inline_stack.empty()) last_balanced = p;
            continue;
        }

        const std::size_t ne = scan_tag_name_end(raw_inner);
        const std::string tag = sentinel::to_lower_ascii(raw_inner.substr(0U, ne));
        const std::string_view attr_blob = raw_inner.substr(ne);
        bool sc = false;
        (void)sanitize_tag_attrs(attr_blob, sc);
        const detail::ForeignNs parent_child_ns =
            inline_stack.empty() ? detail::ForeignNs::Html : inline_stack.back().child_ns;
        const std::string_view enc =
            (tag == "annotation-xml")
                ? detail::extract_attr_value(attr_blob, "encoding")
                : std::string_view{};
        const auto [elem_own_ns, elem_child_ns] =
            detail::resolve_element_namespaces(parent_child_ns, tag, enc);
        const bool in_foreign = (elem_own_ns != detail::ForeignNs::Html);

        if (in_foreign) {
            if (tag == "style" && sc) {
                p = gt + 1U;
                if (inline_stack.empty()) last_balanced = p;
                continue;
            }
            if (detail::is_unsafe_foreign_trace_tag(tag)) break;
            if (!sc) {
                inline_stack.push_back(detail::ForeignStackEntry{
                    tag,
                    elem_own_ns,
                    elem_child_ns,
                });
            }
            p = gt + 1U;
            if (inline_stack.empty()) last_balanced = p;
            continue;
        }

        if (stack_has_foreign_ancestor(inline_stack)) {
            if (detail::is_unsafe_foreign_trace_tag(tag)) break;
            if (tag == "textarea" || tag == "title") {
                const std::size_t cp = detail::find_closing_raw_tag(raw_html, gt + 1U, tag);
                const std::size_t cgt =
                    (cp < raw_html.size()) ? raw_html.find('>', cp) : std::string_view::npos;
                if (cgt == std::string_view::npos || cp > limit) break;
                p = cgt + 1U;
                if (p >= limit) break;
                continue;
            }
            if (detail::is_html_void_tag(tag)) {
                p = gt + 1U;
                continue;
            }
            bool cond_inline_handled = false;
            (void)apply_conditional_inline_tag(tag, inline_stack, cond_inline_handled);
            inline_stack.push_back(detail::ForeignStackEntry{
                tag,
                detail::ForeignNs::Html,
                detail::ForeignNs::Html,
            });
            p = gt + 1U;
            continue;
        }

        if (detail::is_safe_trace_span_void_tag(tag)) {
            p = gt + 1U;
            if (inline_stack.empty()) last_balanced = p;
            continue;
        }
        bool cond_void_handled = false;
        const bool cond_void_ok = is_allowed_conditional_void_tag(tag, inline_stack, cond_void_handled);
        if (cond_void_handled) {
            if (!cond_void_ok) break;
            p = gt + 1U;
            if (inline_stack.empty()) last_balanced = p;
            continue;
        }
        bool cond_inline_handled = false;
        const bool cond_inline_ok =
            apply_conditional_inline_tag(tag, inline_stack, cond_inline_handled);
        if (cond_inline_handled) {
            if (!cond_inline_ok) break;
        } else if (!detail::is_safe_trace_span_inline_tag(tag)) {
            break;
        }
        if (tag == "textarea") {
            const std::size_t cp = detail::find_closing_raw_tag(raw_html, gt + 1U, tag);
            const std::size_t cgt =
                (cp < raw_html.size()) ? raw_html.find('>', cp) : std::string_view::npos;
            if (cgt == std::string_view::npos || cp > limit) break;
            p = cgt + 1U;
            if (inline_stack.empty()) last_balanced = p;
            if (p >= limit) break;
            continue;
        }
        inline_stack.push_back(detail::ForeignStackEntry{
            tag,
            detail::ForeignNs::Html,
            detail::ForeignNs::Html,
        });
        p = gt + 1U;
        if (inline_stack.empty()) last_balanced = p;
    }

    if (p >= limit && !inline_stack.empty()) {
        std::size_t tail = p;
        while (!inline_stack.empty() && tail < raw_html.size()) {
            if (raw_html[tail] != '<' || tail + 1U >= raw_html.size() || raw_html[tail + 1U] != '/') {
                break;
            }
            const std::size_t gt = detail::find_tag_end(raw_html, tail + 1U);
            if (gt == std::string_view::npos) break;
            if (!try_pop_closing_tag(inline_stack, raw_html.substr(tail + 2U, gt - tail - 2U))) break;
            tail = gt + 1U;
        }
        if (inline_stack.empty()) last_balanced = tail;
    }
    return last_balanced;
}

std::string build_sentinel_attrs(const HtmlTraceEntry& entry) {
    const int pct = static_cast<int>(std::lround(std::clamp(entry.confidence, 0.0F, 1.0F) * 100.0F));
    std::string badge = entry.kept ? "KEPT" : "PRUNED";
    badge.append(" \xC2\xB7 ");
    badge.append(entry.predicted_role.empty() ? "block" : entry.predicted_role);
    badge.append(" (");
    badge.append(std::to_string(pct));
    badge.append("%)");
    std::string attrs;
    attrs.append(" data-sentinel-block=\"");
    attrs.append(std::to_string(entry.block_index));
    attrs.append("\" data-sentinel-status=\"");
    attrs.append(entry.kept ? "kept" : "pruned");
    attrs.append("\" data-sentinel-role=\"");
    attrs.append(html_escape_attr(entry.predicted_role));
    attrs.append("\" data-sentinel-badge=\"");
    attrs.append(html_escape_attr(badge));
    attrs.push_back('"');
    return attrs;
}

}

std::string render_annotated_html_snapshot(
    std::string_view raw_html,
    std::string_view effective_base_url,
    std::span<const HtmlTraceEntry> trace) {
    struct PendingTextSpan {
        const HtmlTraceEntry* entry{nullptr};
        bool emitted{false};
    };

    std::unordered_map<std::size_t, const HtmlTraceEntry*> offset_map;
    offset_map.reserve(trace.size());
    std::vector<PendingTextSpan> text_spans;
    for (const auto& entry : trace) {
        if (entry.raw_byte_offset < raw_html.size() &&
            is_annotatable_opening_tag_at(raw_html, entry.raw_byte_offset) &&
            offset_map.find(entry.raw_byte_offset) == offset_map.end()) {
            offset_map.emplace(entry.raw_byte_offset, &entry);
        } else if (entry.raw_byte_offset < raw_html.size() &&
                   entry.raw_byte_end > entry.raw_byte_offset) {
            text_spans.push_back(PendingTextSpan{&entry, false});
        }
    }
    std::sort(
        text_spans.begin(),
        text_spans.end(),
        [](const PendingTextSpan& a, const PendingTextSpan& b) {
            if (a.entry->raw_byte_offset != b.entry->raw_byte_offset) {
                return a.entry->raw_byte_offset < b.entry->raw_byte_offset;
            }
            return a.entry->block_index < b.entry->block_index;
        });

    const std::string head_inj = build_head_injection(effective_base_url);
    bool injected_html_attr = false;
    bool injected_head = false;

    std::string out;
    out.reserve(raw_html.size() + head_inj.size() + trace.size() * 96U + 128U);
    std::size_t active_span_end = std::string_view::npos;
    std::vector<detail::ForeignStackEntry> ns_stack;

    auto close_active_span_if_reached = [&](std::size_t cur_pos) {
        if (active_span_end != std::string_view::npos && cur_pos >= active_span_end) {
            out.append("</span>");
            active_span_end = std::string_view::npos;
        }
    };

    auto emit_text_segment = [&](std::size_t seg_start, std::size_t seg_end) {
        if (seg_start >= seg_end) return;
        std::size_t cur = seg_start;
        if (active_span_end != std::string_view::npos) {
            if (active_span_end > seg_end) {
                out.append(raw_html.substr(cur, seg_end - cur));
                return;
            }
            if (active_span_end > cur) {
                out.append(raw_html.substr(cur, active_span_end - cur));
                cur = active_span_end;
            }
            out.append("</span>");
            active_span_end = std::string_view::npos;
            if (cur >= seg_end) return;
        }
        for (auto& sp : text_spans) {
            if (sp.emitted) continue;
            const HtmlTraceEntry& e = *sp.entry;
            if (e.raw_byte_end <= cur) continue;
            if (e.raw_byte_offset >= seg_end) break;
            const std::size_t wrap_start = std::max(cur, e.raw_byte_offset);
            const std::size_t seg_wrap_end = std::min(seg_end, e.raw_byte_end);
            if (wrap_start >= seg_wrap_end) continue;
            const std::string_view slice = raw_html.substr(wrap_start, seg_wrap_end - wrap_start);
            if (sentinel::trim_ascii(slice).empty() && seg_end < e.raw_byte_end) continue;
            if (wrap_start > cur) out.append(raw_html.substr(cur, wrap_start - cur));
            const std::size_t safe_end =
                compute_safe_inline_span_end(raw_html, wrap_start, e.raw_byte_end);
            out.append("<span");
            out.append(build_sentinel_attrs(e));
            out.push_back('>');
            sp.emitted = true;
            if (safe_end > seg_end) {
                out.append(raw_html.substr(wrap_start, seg_end - wrap_start));
                active_span_end = safe_end;
                return;
            }
            const std::size_t wrap_end = (safe_end > wrap_start) ? safe_end : seg_wrap_end;
            out.append(raw_html.substr(wrap_start, wrap_end - wrap_start));
            out.append("</span>");
            cur = wrap_end;
            if (cur >= seg_end) break;
        }
        if (cur < seg_end) out.append(raw_html.substr(cur, seg_end - cur));
    };

    std::size_t pos = 0U;
    while (pos < raw_html.size()) {
        const std::size_t lt = raw_html.find('<', pos);
        const std::size_t end = (lt == std::string_view::npos) ? raw_html.size() : lt;
        if (end > pos) emit_text_segment(pos, end);
        if (lt == std::string_view::npos) break;
        if (lt + 1U >= raw_html.size()) {
            out.push_back('<');
            pos = raw_html.size();
            close_active_span_if_reached(pos);
            break;
        }
        if (raw_html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = raw_html.find("-->", lt + 4U);
            pos = (ec == std::string_view::npos) ? raw_html.size() : (ec + 3U);
            close_active_span_if_reached(pos);
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(raw_html[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            out.push_back('<');
            pos = lt + 1U;
            close_active_span_if_reached(pos);
            continue;
        }
        if (nxt == '!' || nxt == '?') {
            const std::size_t gt = raw_html.find('>', lt + 2U);
            if (gt == std::string_view::npos) break;
            if (lt + 9U <= raw_html.size() &&
                detail::ascii_iequals(raw_html.substr(lt, 9U), "<!doctype")) {
                out.append(raw_html.substr(lt, gt - lt + 1U));
            }
            pos = gt + 1U;
            close_active_span_if_reached(pos);
            continue;
        }
        const std::size_t gt = detail::find_tag_end(raw_html, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw_inner = raw_html.substr(lt + 1U, gt - lt - 1U);
        pos = gt + 1U;
        if (raw_inner.empty()) {
            close_active_span_if_reached(pos);
            continue;
        }
        if (raw_inner[0] == '/') {
            const std::string_view close_inner = sentinel::trim_ascii(raw_inner.substr(1U));
            const std::string_view raw_close_name =
                close_inner.substr(0U, scan_tag_name_end(close_inner));
            const std::string tag = sentinel::to_lower_ascii(raw_close_name);
            if (tag == "script" || tag == "noscript" || tag == "iframe" ||
                tag == "object" || tag == "embed" || tag == "applet") {
                close_active_span_if_reached(pos);
                continue;
            }
            bool foreign_close = false;
            for (std::size_t idx = ns_stack.size(); idx > 0U; --idx) {
                if (ns_stack[idx - 1U].tag == tag) {
                    foreign_close = (ns_stack[idx - 1U].own_ns != detail::ForeignNs::Html);
                    ns_stack.resize(idx - 1U);
                    break;
                }
            }
            out.append("</");
            out.append(foreign_close ? raw_close_name : std::string_view(tag));
            out.push_back('>');
            close_active_span_if_reached(pos);
            continue;
        }

        const std::size_t name_end = scan_tag_name_end(raw_inner);
        const std::string_view raw_name = raw_inner.substr(0U, name_end);
        const std::string tag = sentinel::to_lower_ascii(raw_name);
        const std::string_view attr_blob = raw_inner.substr(name_end);
        bool self_closing = false;
        const std::string clean_attrs = sanitize_tag_attrs(attr_blob, self_closing);
        const detail::ForeignNs parent_child_ns =
            ns_stack.empty() ? detail::ForeignNs::Html : ns_stack.back().child_ns;
        const std::string_view enc =
            (tag == "annotation-xml")
                ? detail::extract_attr_value(attr_blob, "encoding")
                : std::string_view{};
        const auto [elem_own_ns, elem_child_ns] =
            detail::resolve_element_namespaces(parent_child_ns, tag, enc);
        const bool in_foreign = (elem_own_ns != detail::ForeignNs::Html);

        if (tag == "script") {
            if (in_foreign && self_closing) {
                close_active_span_if_reached(pos);
                continue;
            }
            const std::size_t cp = detail::find_closing_raw_tag(raw_html, pos, "script");
            const std::size_t cgt = (cp < raw_html.size()) ? raw_html.find('>', cp) : std::string_view::npos;
            pos = (cgt == std::string_view::npos) ? raw_html.size() : (cgt + 1U);
            close_active_span_if_reached(pos);
            continue;
        }
        if (tag == "style") {
            if (in_foreign && self_closing) {
                out.append("<style");
                out.append(clean_attrs);
                out.append(" />");
                close_active_span_if_reached(pos);
                continue;
            }
            out.append("<style");
            out.append(clean_attrs);
            out.push_back('>');
            const std::size_t cp = detail::find_closing_raw_tag(raw_html, pos, "style");
            if (cp > pos) out.append(raw_html.substr(pos, cp - pos));
            if (cp < raw_html.size()) {
                const std::size_t cgt = raw_html.find('>', cp);
                out.append("</style>");
                pos = (cgt == std::string_view::npos) ? raw_html.size() : (cgt + 1U);
            } else {
                pos = raw_html.size();
            }
            close_active_span_if_reached(pos);
            continue;
        }
        if (tag == "noscript" || tag == "iframe" || tag == "object" || tag == "applet") {
            if (!(in_foreign && self_closing)) {
                pos = detail::skip_nested_element(raw_html, pos, tag);
            }
            close_active_span_if_reached(pos);
            continue;
        }
        if (tag == "embed" || tag == "base") {
            close_active_span_if_reached(pos);
            continue;
        }
        if (tag == "meta" && is_meta_blocked(attr_blob)) {
            close_active_span_if_reached(pos);
            continue;
        }
        if (!in_foreign && (tag == "textarea" || tag == "title")) {
            out.push_back('<');
            out.append(tag);
            out.append(clean_attrs);
            const auto tit = offset_map.find(lt);
            if (tit != offset_map.end() && !is_non_annotatable_tag(tag)) {
                out.append(build_sentinel_attrs(*tit->second));
            }
            out.push_back('>');
            const std::size_t cp = detail::find_closing_raw_tag(raw_html, pos, tag);
            if (cp > pos) out.append(raw_html.substr(pos, cp - pos));
            if (cp < raw_html.size()) {
                const std::size_t cgt = raw_html.find('>', cp);
                out.append("</");
                out.append(tag);
                out.push_back('>');
                pos = (cgt == std::string_view::npos) ? raw_html.size() : (cgt + 1U);
            } else {
                pos = raw_html.size();
            }
            close_active_span_if_reached(pos);
            continue;
        }

        out.push_back('<');
        out.append(in_foreign ? raw_name : std::string_view(tag));
        out.append(clean_attrs);

        if (tag == "html" && !injected_html_attr) {
            out.append(" data-sentinel-xray=\"1\"");
            injected_html_attr = true;
        }

        const auto tit = offset_map.find(lt);
        if (tit != offset_map.end() && !is_non_annotatable_tag(tag)) {
            out.append(build_sentinel_attrs(*tit->second));
        }

        const bool emit_sc =
            self_closing && (in_foreign || detail::is_html_void_tag(tag));
        const bool effective_sc = in_foreign ? self_closing : detail::is_html_void_tag(tag);

        if (emit_sc) {
            out.append(" />");
        } else {
            out.push_back('>');
        }
        if (!effective_sc && ns_stack.size() < kMaxSnapshotNsDepth &&
            (!ns_stack.empty() || in_foreign)) {
            ns_stack.push_back(detail::ForeignStackEntry{
                tag,
                elem_own_ns,
                elem_child_ns,
            });
        }

        if (tag == "head" && !injected_head && !effective_sc) {
            out.append(head_inj);
            injected_head = true;
        }
        close_active_span_if_reached(pos);
    }
    if (active_span_end != std::string_view::npos) {
        out.append("</span>");
        active_span_end = std::string_view::npos;
    }

    if (!injected_html_attr && !injected_head) {
        return "<!DOCTYPE html><html data-sentinel-xray=\"1\"><head><meta charset=\"utf-8\">" +
               head_inj + "</head><body>" + out + "</body></html>";
    }
    if (!injected_head) {
        const std::size_t html_gt = out.find("<html");
        if (html_gt != std::string::npos) {
            const std::size_t close_gt = out.find('>', html_gt);
            if (close_gt != std::string::npos) {
                out.insert(close_gt + 1U, "<head>" + head_inj + "</head>");
                return out;
            }
        }
        return "<head>" + head_inj + "</head>" + out;
    }
    return out;
}

}

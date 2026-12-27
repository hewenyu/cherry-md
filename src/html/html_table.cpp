#include "sentinel/html/html_table_code.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "html_scan_utils.hpp"
#include "sentinel/html/html_parser.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

constexpr std::size_t kMaxTableCols = 32U;
constexpr std::size_t kMaxTableRows = 512U;
constexpr std::size_t kMaxColspan = 16U;

bool is_code_table_class(std::string_view cls) noexcept {
    static constexpr std::array<std::string_view, 6> kCodeTableClasses{
        "hljs-ln",
        "highlighttable",
        "rouge-table",
        "syntaxhighlighter",
        "code-table",
        "line-numbers",
    };
    return detail::has_exact_css_class(cls, kCodeTableClasses);
}

bool is_explicit_code_cell_class(std::string_view cls) noexcept {
    static constexpr std::array<std::string_view, 2> kCodeCellClasses{
        "hljs-ln-code",
        "blob-code",
    };
    return detail::has_exact_css_class(cls, kCodeCellClasses);
}

bool is_presentation_role(std::string_view role) noexcept {
    const std::string_view trimmed = sentinel::trim_ascii(role);
    return detail::ascii_iequals(trimmed, "presentation") ||
           detail::ascii_iequals(trimmed, "none");
}

std::string normalize_cr_lf(std::string_view raw) {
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

bool is_layout_breaker_tag(std::string_view tag) noexcept {
    return tag == "table" || tag == "article" || tag == "main" || tag == "nav" ||
           tag == "aside" || tag == "header" || tag == "footer" || tag == "section" ||
           tag == "form" || tag == "h1" || tag == "h2" || tag == "h3";
}

std::size_t parse_clamped_colspan(std::string_view raw) noexcept {
    const std::string_view trimmed = sentinel::trim_ascii(raw);
    if (trimmed.empty()) return 1U;
    std::size_t val = 0U;
    bool any_digit = false;
    for (const char ch : trimmed) {
        if (ch < '0' || ch > '9') break;
        any_digit = true;
        val = val * 10U + static_cast<std::size_t>(ch - '0');
        if (val >= kMaxColspan) return kMaxColspan;
    }
    return (!any_digit || val == 0U) ? 1U : val;
}

std::string normalize_gfm_cell(std::string_view raw) {
    std::vector<std::string> lines;
    std::size_t i = 0U;
    while (i <= raw.size()) {
        const std::size_t nl = raw.find('\n', i);
        const std::string_view seg =
            (nl == std::string_view::npos) ? raw.substr(i) : raw.substr(i, nl - i);
        std::string line;
        line.reserve(seg.size());
        bool prev_sp = false;
        for (const char ch : seg) {
            if (ch == '\r') continue;
            if (ch == ' ' || ch == '\t' || ch == '\f') {
                if (!line.empty() && !prev_sp) {
                    line.push_back(' ');
                    prev_sp = true;
                }
            } else if (ch == '|') {
                line.append("\\|");
                prev_sp = false;
            } else {
                line.push_back(ch);
                prev_sp = false;
            }
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
        if (nl == std::string_view::npos) break;
        i = nl + 1U;
    }
    std::string out;
    for (std::size_t k = 0U; k < lines.size(); ++k) {
        if (k > 0U) out.append("<br>");
        out.append(lines[k]);
    }
    return out;
}

bool is_sequential_line_numbers(const std::vector<std::string>& col0_values) noexcept {
    std::vector<long long> nums;
    for (const auto& cell : col0_values) {
        std::size_t i = 0U;
        while (i < cell.size()) {
            while (i < cell.size() && std::isspace(static_cast<unsigned char>(cell[i])) != 0) ++i;
            if (i >= cell.size()) break;
            const std::size_t start = i;
            while (i < cell.size() && std::isspace(static_cast<unsigned char>(cell[i])) == 0) ++i;
            const std::string_view tok = std::string_view(cell).substr(start, i - start);
            if (tok.empty() || tok.size() > 9U) return false;
            long long v = 0;
            for (const char ch : tok) {
                if (ch < '0' || ch > '9') return false;
                v = v * 10 + (ch - '0');
            }
            nums.push_back(v);
        }
    }
    if (nums.size() < 2U) return false;
    for (std::size_t i = 1U; i < nums.size(); ++i) {
        if (nums[i] != nums[i - 1U] + 1) return false;
    }
    return true;
}

}

ExtractedTableResult parse_table_subtree(
    std::string_view html,
    std::size_t after_open_gt,
    std::string_view table_cls,
    std::string_view table_id,
    std::string_view parent_cls,
    std::string_view table_role,
    bool preserve_edge_blank_lines) {
    (void)table_id;
    ExtractedTableResult res;

    std::size_t pos = after_open_gt;
    std::size_t depth = 1U;
    std::size_t inner_end = html.size();
    bool saw_layout_breaker = false;
    bool saw_nested_table = false;
    bool saw_gutter_td = false;
    bool saw_explicit_code_cell = false;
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
            if (detail::ascii_iequals(inner.substr(0U, ne), "table")) {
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
            const std::string tag = sentinel::to_lower_ascii(st.raw_name);
            pos = gt + 1U;
            if (tag == "script" || tag == "style") {
                const std::size_t cp = detail::find_closing_raw_tag(html, pos, tag);
                const std::size_t cgt = (cp < html.size()) ? html.find('>', cp) : std::string_view::npos;
                pos = (cgt == std::string_view::npos) ? html.size() : (cgt + 1U);
                continue;
            }
            if (tag == "table") {
                saw_nested_table = true;
                saw_layout_breaker = true;
                if (!st.self_closing) {
                    ++depth;
                }
            } else if (is_layout_breaker_tag(tag)) {
                saw_layout_breaker = true;
            }
            if (depth == 1U && (tag == "td" || tag == "th") && detail::is_gutter_class(st.cls)) {
                saw_gutter_td = true;
            }
            if (depth == 1U && (tag == "td" || tag == "th") && is_explicit_code_cell_class(st.cls)) {
                saw_explicit_code_cell = true;
            }
            continue;
        }
        pos = lt + 1U;
    }

    res.end_pos = std::min(pos, html.size());
    if (is_presentation_role(table_role) || saw_nested_table) {
        res.is_layout_table = true;
        return res;
    }
    const std::string_view body_html = html.substr(after_open_gt, inner_end - after_open_gt);
    const bool has_code_table_cls = is_code_table_class(table_cls);
    const bool pre_explicit_code_table =
        has_code_table_cls || saw_gutter_td || saw_explicit_code_cell;
    if (!pre_explicit_code_table && saw_layout_breaker) {
        res.is_layout_table = true;
        return res;
    }

    struct RawCell {
        std::string gfm_text{};
        std::string raw_code_text{};
        std::size_t colspan{1U};
        bool is_gutter{false};
        bool is_explicit_code_cell{false};
        bool has_pre{false};
        bool has_code{false};
        bool is_th{false};
        std::size_t block_child_count{0U};
    };
    struct RawRow {
        std::vector<RawCell> cells{};
        bool in_thead{false};
    };

    std::vector<RawRow> rows;
    bool in_thead = false;
    bool in_row = false;
    bool in_cell = false;
    bool any_th = false;
    int link_depth = 0;
    int code_depth = 0;
    int pre_depth = 0;
    RawRow cur_row;
    std::string cell_gfm_buf;
    std::string cell_code_buf;
    std::string cell_inline_code;
    std::size_t cell_colspan = 1U;
    bool cell_td_is_gutter = false;
    bool cell_saw_child_gutter = false;
    bool cell_has_non_gutter_content = false;
    bool cell_is_explicit_code_cell = false;
    bool cell_has_pre = false;
    bool cell_has_code = false;
    bool cell_is_th = false;
    std::size_t cell_block_children = 0U;
    std::string detected_lang = detect_code_language(table_cls, {}, {});

    auto flush_inline_code = [&]() {
        if (cell_inline_code.empty()) return;
        const std::string norm = detail::normalize_whitespace(cell_inline_code, false);
        cell_inline_code.clear();
        if (!norm.empty()) cell_gfm_buf.append(format_inline_code_span(norm));
    };

    auto flush_cell = [&]() {
        if (!in_cell) return;
        flush_inline_code();
        RawCell c;
        c.gfm_text = normalize_gfm_cell(cell_gfm_buf);
        c.raw_code_text = cell_code_buf;
        c.colspan = cell_colspan;
        c.is_gutter =
            cell_td_is_gutter ||
            (cell_saw_child_gutter && !cell_has_non_gutter_content && !cell_has_pre && !cell_has_code);
        c.is_explicit_code_cell = cell_is_explicit_code_cell;
        c.has_pre = cell_has_pre;
        c.has_code = cell_has_code;
        c.is_th = cell_is_th;
        c.block_child_count = cell_block_children;
        if (cur_row.cells.size() < kMaxTableCols) cur_row.cells.push_back(std::move(c));
        cell_gfm_buf.clear();
        cell_code_buf.clear();
        cell_inline_code.clear();
        cell_colspan = 1U;
        cell_td_is_gutter = false;
        cell_saw_child_gutter = false;
        cell_has_non_gutter_content = false;
        cell_is_explicit_code_cell = false;
        cell_has_pre = false;
        cell_has_code = false;
        cell_is_th = false;
        cell_block_children = 0U;
        in_cell = false;
        code_depth = 0;
        pre_depth = 0;
        link_depth = 0;
    };

    auto flush_row = [&]() {
        flush_cell();
        if (in_row && !cur_row.cells.empty() && rows.size() < kMaxTableRows) {
            rows.push_back(std::move(cur_row));
        }
        cur_row = RawRow{};
        in_row = false;
    };

    std::size_t p = 0U;
    while (p < body_html.size()) {
        const std::size_t lt = body_html.find('<', p);
        const std::size_t end = (lt == std::string_view::npos) ? body_html.size() : lt;
        if (end > p && in_cell) {
            const std::string decoded = decode_html_entities(body_html.substr(p, end - p));
            cell_code_buf.append(decoded);
            if (code_depth > 0) cell_inline_code.append(decoded);
            else cell_gfm_buf.append(decoded);
            const std::size_t non_ws = detail::count_non_ws_codepoints(decoded);
            if (non_ws > 0U) cell_has_non_gutter_content = true;
            if (link_depth > 0) res.link_char_count += non_ws;
        }
        if (lt == std::string_view::npos || lt + 1U >= body_html.size()) break;
        if (body_html.substr(lt, 4U) == "<!--") {
            const std::size_t ec = body_html.find("-->", lt + 4U);
            p = (ec == std::string_view::npos) ? body_html.size() : (ec + 3U);
            continue;
        }
        const unsigned char nxt = static_cast<unsigned char>(body_html[lt + 1U]);
        if (nxt != '/' && std::isalpha(nxt) == 0 && nxt != '!' && nxt != '?') {
            if (in_cell) {
                cell_code_buf.push_back('<');
                if (code_depth > 0) cell_inline_code.push_back('<');
                else cell_gfm_buf.push_back('<');
                cell_has_non_gutter_content = true;
            }
            p = lt + 1U;
            continue;
        }
        const std::size_t gt = detail::find_tag_end(body_html, lt + 1U);
        if (gt == std::string_view::npos) break;
        const std::string_view raw_inner = body_html.substr(lt + 1U, gt - lt - 1U);
        p = gt + 1U;
        if (raw_inner.empty() || raw_inner[0] == '!' || raw_inner[0] == '?') continue;
        if (raw_inner[0] == '/') {
            const std::string_view ci = sentinel::trim_ascii(raw_inner.substr(1U));
            std::size_t ne = 0U;
            while (ne < ci.size() &&
                   std::isspace(static_cast<unsigned char>(ci[ne])) == 0 &&
                   ci[ne] != '/') {
                ++ne;
            }
            const std::string tag = sentinel::to_lower_ascii(ci.substr(0U, ne));
            if (tag == "thead") in_thead = false;
            else if (tag == "tr") flush_row();
            else if (tag == "td" || tag == "th") flush_cell();
            else if (tag == "a" && link_depth > 0) --link_depth;
            else if (tag == "pre" && pre_depth > 0) --pre_depth;
            else if (tag == "code" && code_depth > 0) {
                --code_depth;
                if (code_depth == 0) flush_inline_code();
            } else if ((tag == "div" || tag == "p" || tag == "li") && in_cell) {
                if (!cell_code_buf.empty() && cell_code_buf.back() != '\n') cell_code_buf.push_back('\n');
                cell_gfm_buf.push_back('\n');
            }
            continue;
        }
        const detail::SubTagInfo st = detail::parse_sub_start_tag(raw_inner);
        const std::string tag = sentinel::to_lower_ascii(st.raw_name);
        if (tag == "script" || tag == "style") {
            const std::size_t cp = detail::find_closing_raw_tag(body_html, p, tag);
            const std::size_t cgt = (cp < body_html.size()) ? body_html.find('>', cp) : std::string_view::npos;
            p = (cgt == std::string_view::npos) ? body_html.size() : (cgt + 1U);
            continue;
        }
        if (tag == "noscript" || (tag == "svg" && !st.self_closing)) {
            p = detail::skip_nested_element(body_html, p, tag);
            continue;
        }
        if (detected_lang.empty() && (tag == "pre" || tag == "code" || tag == "td" || tag == "div")) {
            detected_lang = detect_code_language(st.cls, st.data_lang, st.data_language);
        }
        if (tag == "thead") in_thead = true;
        else if (tag == "tr") {
            flush_row();
            in_row = true;
            cur_row.in_thead = in_thead;
        } else if (tag == "td" || tag == "th") {
            if (!in_row) {
                in_row = true;
                cur_row.in_thead = in_thead;
            }
            flush_cell();
            in_cell = true;
            cell_colspan = parse_clamped_colspan(st.colspan);
            cell_td_is_gutter = detail::is_gutter_class(st.cls);
            cell_is_explicit_code_cell = is_explicit_code_cell_class(st.cls);
            cell_is_th = (tag == "th");
            if (cell_is_th) any_th = true;
        } else if ((tag == "div" || tag == "span") && in_cell) {
            if (detail::is_gutter_class(st.cls)) {
                if (pre_depth == 0 && code_depth == 0) {
                    cell_saw_child_gutter = true;
                }
                if (!st.self_closing) {
                    p = detail::skip_nested_element(body_html, p, tag);
                }
                continue;
            }
            if (tag == "div") ++cell_block_children;
        } else if (tag == "p" && in_cell) {
            ++cell_block_children;
        } else if (tag == "br" && in_cell) {
            cell_code_buf.push_back('\n');
            cell_gfm_buf.push_back('\n');
        } else if (tag == "a" && !st.self_closing) {
            ++link_depth;
        } else if (tag == "pre" && in_cell) {
            cell_has_pre = true;
            if (!st.self_closing) ++pre_depth;
        } else if (tag == "code" && in_cell) {
            cell_has_code = true;
            if (!st.self_closing) ++code_depth;
        }
    }
    flush_row();

    bool any_explicit_gutter_cell = false;
    bool any_explicit_code_cell = false;
    bool any_row_has_non_gutter_cell = false;
    bool all_two_col = !rows.empty();
    bool any_pre_in_col1 = false;
    std::vector<std::string> col0_vals;
    col0_vals.reserve(rows.size());
    for (const auto& r : rows) {
        if (r.cells.size() != 2U) {
            all_two_col = false;
        } else {
            col0_vals.push_back(r.cells[0].raw_code_text);
            if (r.cells[1].has_pre) any_pre_in_col1 = true;
        }
        bool row_has_non_gutter = false;
        for (const auto& c : r.cells) {
            if (c.is_gutter) {
                any_explicit_gutter_cell = true;
            } else {
                row_has_non_gutter = true;
            }
            if (c.is_explicit_code_cell) any_explicit_code_cell = true;
        }
        if (row_has_non_gutter) any_row_has_non_gutter_cell = true;
    }

    const bool is_unlabelled_col0_seq_gutter =
        !any_explicit_gutter_cell && all_two_col && any_pre_in_col1 &&
        is_sequential_line_numbers(col0_vals);
    const bool should_emit_code_block =
        is_unlabelled_col0_seq_gutter ||
        has_code_table_cls ||
        any_explicit_code_cell ||
        (any_explicit_gutter_cell && any_row_has_non_gutter_cell);

    if (should_emit_code_block) {
        std::size_t max_row_cols = 0U;
        for (const auto& r : rows) {
            max_row_cols = std::max(max_row_cols, r.cells.size());
        }
        std::vector<std::size_t> col_gutter_count(max_row_cols, 0U);
        std::vector<std::size_t> col_code_count(max_row_cols, 0U);
        bool explicit_gutter_uses_code_or_pre = false;
        for (const auto& r : rows) {
            for (std::size_t c_idx = 0U; c_idx < r.cells.size(); ++c_idx) {
                if (r.cells[c_idx].is_gutter) {
                    ++col_gutter_count[c_idx];
                    if (r.cells[c_idx].has_pre || r.cells[c_idx].has_code) {
                        explicit_gutter_uses_code_or_pre = true;
                    }
                }
                if (r.cells[c_idx].is_explicit_code_cell) {
                    ++col_code_count[c_idx];
                }
            }
        }
        std::vector<bool> skip_col(max_row_cols, false);
        bool any_code_col = false;
        for (std::size_t c_idx = 0U; c_idx < max_row_cols; ++c_idx) {
            if (col_code_count[c_idx] > 0U) {
                any_code_col = true;
            }
        }
        if (any_explicit_code_cell && any_code_col) {
            for (std::size_t c_idx = 0U; c_idx < max_row_cols; ++c_idx) {
                skip_col[c_idx] = (col_code_count[c_idx] == 0U);
            }
        } else if (any_explicit_gutter_cell && max_row_cols > 0U) {
            bool all_skipped = true;
            for (std::size_t c_idx = 0U; c_idx < max_row_cols; ++c_idx) {
                skip_col[c_idx] = (col_gutter_count[c_idx] > 0U && col_code_count[c_idx] == 0U);
                if (!skip_col[c_idx]) {
                    all_skipped = false;
                }
            }
            if (all_skipped) {
                std::size_t best_keep = 0U;
                std::size_t best_count = col_gutter_count[0];
                for (std::size_t c_idx = 0U; c_idx < max_row_cols; ++c_idx) {
                    if (col_gutter_count[c_idx] <= best_count) {
                        best_count = col_gutter_count[c_idx];
                        best_keep = c_idx;
                    }
                }
                skip_col[best_keep] = false;
            }
        } else if ((is_unlabelled_col0_seq_gutter || has_code_table_cls) && max_row_cols >= 2U) {
            skip_col[0] = true;
        }

        auto is_digits_or_empty_text = [](std::string_view s) noexcept -> bool {
            std::string_view trimmed = sentinel::trim_ascii(s);
            if (trimmed.empty()) {
                return true;
            }
            if (trimmed.back() == '.') {
                trimmed.remove_suffix(1U);
                if (trimmed.empty()) {
                    return false;
                }
            }
            for (const char ch : trimmed) {
                if (ch < '0' || ch > '9') {
                    return false;
                }
            }
            return true;
        };

        auto is_non_numeric_code_wrapped = [&](const RawCell& c) noexcept -> bool {
            return (c.has_pre || c.has_code) && !is_digits_or_empty_text(c.raw_code_text);
        };

        bool any_skipped_col = any_explicit_gutter_cell || any_explicit_code_cell;
        for (const bool sk : skip_col) {
            if (sk) {
                any_skipped_col = true;
                break;
            }
        }

        std::string combined;
        bool prev_row_ended_with_nl = false;
        for (std::size_t r_idx = 0U; r_idx < rows.size(); ++r_idx) {
            const auto& r = rows[r_idx];
            bool row_has_gutter = false;
            bool row_has_code = false;
            for (const auto& c : r.cells) {
                if (c.is_gutter) {
                    row_has_gutter = true;
                }
                if (c.is_explicit_code_cell) {
                    row_has_code = true;
                }
            }
            std::string row_code;
            for (std::size_t c_idx = 0U; c_idx < r.cells.size(); ++c_idx) {
                const auto& c = r.cells[c_idx];
                if (row_has_gutter) {
                    if (c.is_gutter) {
                        continue;
                    }
                } else if (row_has_code) {
                    if (!c.is_explicit_code_cell) {
                        continue;
                    }
                } else if (r.cells.size() == 1U && max_row_cols >= 2U) {
                    if (any_skipped_col && c.colspan < max_row_cols &&
                        !(c.has_pre || c.has_code) &&
                        is_digits_or_empty_text(c.raw_code_text)) {
                        continue;
                    }
                } else if (r.cells.size() == 2U) {
                    const bool c0_wrapped = r.cells[0].has_pre || r.cells[0].has_code;
                    const bool c1_wrapped = r.cells[1].has_pre || r.cells[1].has_code;
                    const bool c0_non_num_code = is_non_numeric_code_wrapped(r.cells[0]);
                    const bool c1_non_num_code = is_non_numeric_code_wrapped(r.cells[1]);
                    const bool c0_digits = is_digits_or_empty_text(r.cells[0].raw_code_text);
                    const bool c1_digits = is_digits_or_empty_text(r.cells[1].raw_code_text);
                    if (c0_non_num_code && !c1_non_num_code && c1_digits) {
                        if (c_idx == 1U) {
                            continue;
                        }
                    } else if (c1_non_num_code && !c0_non_num_code && c0_digits) {
                        if (c_idx == 0U) {
                            continue;
                        }
                    } else if (c0_digits != c1_digits) {
                        if ((c_idx == 0U && c0_digits) || (c_idx == 1U && c1_digits)) {
                            continue;
                        }
                    } else if (c0_digits && c1_digits &&
                               !explicit_gutter_uses_code_or_pre &&
                               (c0_wrapped != c1_wrapped)) {
                        if ((c_idx == 0U && !c0_wrapped) || (c_idx == 1U && !c1_wrapped)) {
                            continue;
                        }
                    } else if (c_idx < skip_col.size() && skip_col[c_idx]) {
                        continue;
                    }
                } else {
                    if (c_idx < skip_col.size() && skip_col[c_idx]) {
                        continue;
                    }
                }
                row_code.append(c.raw_code_text);
            }
            row_code = normalize_cr_lf(row_code);
            if (r_idx > 0U && !prev_row_ended_with_nl) {
                combined.push_back('\n');
            }
            combined.append(row_code);
            prev_row_ended_with_nl = (!row_code.empty() && row_code.back() == '\n');
        }
        res.is_code_gutter_table = true;
        res.code_language = detected_lang.empty() ? detect_code_language(parent_cls, {}, {}) : detected_lang;
        const std::string trimmed = detail::trim_code_blank_lines(combined);
        res.content = trimmed.empty() ? std::string{} : (preserve_edge_blank_lines ? combined : trimmed);
        res.link_char_count = 0U;
        return res;
    }

    if (saw_layout_breaker) {
        res.is_layout_table = true;
        return res;
    }

    if (rows.size() == 1U && rows[0].cells.size() == 1U && !any_th) {
        const auto& only = rows[0].cells[0];
        if (only.block_child_count >= 1U || only.gfm_text.size() >= 180U ||
            only.gfm_text.find("<br>") != std::string::npos) {
            res.is_layout_table = true;
            return res;
        }
    }

    if (!any_th && rows.size() >= 1U) {
        std::size_t col_cap = 0U;
        std::size_t max_cell_len = 0U;
        bool has_br_prose = false;
        for (const auto& r : rows) {
            col_cap = std::max(col_cap, r.cells.size());
            for (const auto& c : r.cells) {
                max_cell_len = std::max(max_cell_len, c.gfm_text.size());
                if (c.gfm_text.size() >= 200U && c.gfm_text.find("<br>") != std::string::npos) {
                    has_br_prose = true;
                }
            }
        }
        if ((col_cap <= 1U && max_cell_len >= 180U) || has_br_prose) {
            res.is_layout_table = true;
            return res;
        }
    }

    std::vector<std::vector<std::string>> head_rows;
    std::vector<std::vector<std::string>> body_rows;
    std::size_t max_cols = 0U;
    for (const auto& r : rows) {
        std::vector<std::string> expanded;
        bool any_non_empty = false;
        for (const auto& c : r.cells) {
            if (!c.gfm_text.empty()) any_non_empty = true;
            const std::size_t span = std::min(c.colspan, kMaxTableCols - expanded.size());
            if (span == 0U) break;
            expanded.push_back(c.gfm_text);
            for (std::size_t k = 1U; k < span; ++k) expanded.emplace_back();
        }
        if (!any_non_empty || expanded.empty()) continue;
        max_cols = std::max(max_cols, expanded.size());
        if (r.in_thead) head_rows.push_back(std::move(expanded));
        else body_rows.push_back(std::move(expanded));
    }

    std::vector<std::vector<std::string>> ordered;
    ordered.reserve(head_rows.size() + body_rows.size());
    for (auto& r : head_rows) ordered.push_back(std::move(r));
    for (auto& r : body_rows) ordered.push_back(std::move(r));
    if (ordered.empty() || max_cols == 0U) return res;
    max_cols = std::min(max_cols, kMaxTableCols);

    std::ostringstream oss;
    auto emit_row = [&](const std::vector<std::string>& row) {
        oss << '|';
        for (std::size_t c = 0U; c < max_cols; ++c) {
            oss << ' ';
            if (c < row.size()) oss << row[c];
            oss << " |";
        }
    };
    emit_row(ordered[0]);
    oss << "\n|";
    for (std::size_t c = 0U; c < max_cols; ++c) oss << " --- |";
    for (std::size_t r = 1U; r < ordered.size(); ++r) {
        oss << '\n';
        emit_row(ordered[r]);
    }
    res.content = oss.str();
    return res;
}

}

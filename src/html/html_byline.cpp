#include "sentinel/html/html_byline.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <string>
#include <string_view>

#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

bool is_digit_char(char ch) noexcept {
    return ch >= '0' && ch <= '9';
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

std::size_t find_ci(std::string_view haystack, std::string_view needle, std::size_t from = 0U) noexcept {
    if (needle.empty() || from > haystack.size() || needle.size() > haystack.size() - from) {
        return std::string_view::npos;
    }
    for (std::size_t i = from; i + needle.size() <= haystack.size(); ++i) {
        if (ascii_iequals(haystack.substr(i, needle.size()), needle)) {
            return i;
        }
    }
    return std::string_view::npos;
}

bool parse_int_digits(std::string_view s, int& out) noexcept {
    if (s.empty() || s.size() > 4U) {
        return false;
    }
    int v = 0;
    for (const char ch : s) {
        if (!is_digit_char(ch)) {
            return false;
        }
        v = v * 10 + (ch - '0');
    }
    out = v;
    return true;
}

bool is_leap_year(int y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int days_in_month(int y, int m) noexcept {
    static constexpr std::array<int, 12> kDays{
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (m < 1 || m > 12) {
        return 0;
    }
    if (m == 2 && is_leap_year(y)) {
        return 29;
    }
    return kDays[static_cast<std::size_t>(m - 1)];
}

bool valid_ymd(int y, int m, int d) noexcept {
    if (y < 1990 || y > 2099 || m < 1 || m > 12) {
        return false;
    }
    return d >= 1 && d <= days_in_month(y, m);
}

std::string format_date_iso(int y, int m, int d, int hh, int mm, int ss, bool has_time, bool has_sec) {
    char buf[32]{};
    if (has_time && has_sec) {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d", y, m, d, hh, mm, ss);
    } else if (has_time) {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d", y, m, d, hh, mm);
    } else {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    }
    return std::string(buf);
}

void try_parse_trailing_time(
    std::string_view text,
    std::size_t pos,
    int& hh,
    int& mm,
    int& ss,
    bool& has_time,
    bool& has_sec) noexcept {
    has_time = false;
    has_sec = false;
    std::size_t p = pos;
    while (p < text.size() && (text[p] == ' ' || text[p] == 'T' || text[p] == 't' || text[p] == '\t')) {
        ++p;
    }
    if (p + 4U > text.size()) {
        return;
    }
    std::size_t h_end = p;
    while (h_end < text.size() && h_end - p < 2U && is_digit_char(text[h_end])) {
        ++h_end;
    }
    if (h_end == p || h_end >= text.size() || text[h_end] != ':') {
        return;
    }
    const std::size_t m_start = h_end + 1U;
    std::size_t m_end = m_start;
    while (m_end < text.size() && m_end - m_start < 2U && is_digit_char(text[m_end])) {
        ++m_end;
    }
    if (m_end - m_start != 2U) {
        return;
    }
    int h = 0;
    int m = 0;
    if (!parse_int_digits(text.substr(p, h_end - p), h) ||
        !parse_int_digits(text.substr(m_start, 2U), m)) {
        return;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) {
        return;
    }
    hh = h;
    mm = m;
    has_time = true;

    if (m_end + 3U <= text.size() && text[m_end] == ':' &&
        is_digit_char(text[m_end + 1U]) && is_digit_char(text[m_end + 2U])) {
        int s = 0;
        if (parse_int_digits(text.substr(m_end + 1U, 2U), s) && s >= 0 && s <= 59) {
            ss = s;
            has_sec = true;
        }
    }
}

int parse_english_month(std::string_view token) noexcept {
    struct MonthEntry {
        std::string_view name;
        int month;
    };
    static constexpr std::array<MonthEntry, 25> kMonths{{
        {"january", 1}, {"jan", 1},
        {"february", 2}, {"feb", 2},
        {"march", 3}, {"mar", 3},
        {"april", 4}, {"apr", 4},
        {"may", 5},
        {"june", 6}, {"jun", 6},
        {"july", 7}, {"jul", 7},
        {"august", 8}, {"aug", 8},
        {"september", 9}, {"sept", 9}, {"sep", 9},
        {"october", 10}, {"oct", 10},
        {"november", 11}, {"nov", 11},
        {"december", 12}, {"dec", 12},
    }};
    for (const auto& entry : kMonths) {
        if (ascii_iequals(token, entry.name)) {
            return entry.month;
        }
    }
    return 0;
}

std::string find_numeric_or_cjk_date(std::string_view text) {
    static constexpr std::string_view kNian = "\xE5\xB9\xB4";
    static constexpr std::string_view kYue = "\xE6\x9C\x88";
    static constexpr std::string_view kRi = "\xE6\x97\xA5";
    static constexpr std::string_view kHao = "\xE5\x8F\xB7";

    for (std::size_t i = 0U; i + 7U <= text.size(); ++i) {
        if (!is_digit_char(text[i])) {
            continue;
        }
        if (i > 0U && is_digit_char(text[i - 1U])) {
            continue;
        }
        if (i + 4U > text.size() || !is_digit_char(text[i + 1U]) ||
            !is_digit_char(text[i + 2U]) || !is_digit_char(text[i + 3U])) {
            continue;
        }
        int year = 0;
        if (!parse_int_digits(text.substr(i, 4U), year) || year < 1990 || year > 2099) {
            continue;
        }
        const std::size_t after_y = i + 4U;

        if (after_y + kNian.size() <= text.size() &&
            text.substr(after_y, kNian.size()) == kNian) {
            std::size_t p = after_y + kNian.size();
            while (p < text.size() && text[p] == ' ') ++p;
            const std::size_t m_start = p;
            while (p < text.size() && p - m_start < 2U && is_digit_char(text[p])) ++p;
            int month = 0;
            if (p > m_start && parse_int_digits(text.substr(m_start, p - m_start), month) &&
                p + kYue.size() <= text.size() && text.substr(p, kYue.size()) == kYue) {
                p += kYue.size();
                while (p < text.size() && text[p] == ' ') ++p;
                const std::size_t d_start = p;
                while (p < text.size() && p - d_start < 2U && is_digit_char(text[p])) ++p;
                int day = 0;
                if (p > d_start && parse_int_digits(text.substr(d_start, p - d_start), day) &&
                    valid_ymd(year, month, day)) {
                    if (p + kRi.size() <= text.size() && text.substr(p, kRi.size()) == kRi) {
                        p += kRi.size();
                    } else if (p + kHao.size() <= text.size() && text.substr(p, kHao.size()) == kHao) {
                        p += kHao.size();
                    }
                    int hh = 0, mm = 0, ss = 0;
                    bool has_time = false, has_sec = false;
                    try_parse_trailing_time(text, p, hh, mm, ss, has_time, has_sec);
                    return format_date_iso(year, month, day, hh, mm, ss, has_time, has_sec);
                }
            }
        }

        if (after_y < text.size() && (text[after_y] == '-' || text[after_y] == '/' || text[after_y] == '.')) {
            const char sep = text[after_y];
            std::size_t p = after_y + 1U;
            const std::size_t m_start = p;
            while (p < text.size() && p - m_start < 2U && is_digit_char(text[p])) ++p;
            int month = 0;
            if (p > m_start && parse_int_digits(text.substr(m_start, p - m_start), month) &&
                p < text.size() && text[p] == sep) {
                ++p;
                const std::size_t d_start = p;
                while (p < text.size() && p - d_start < 2U && is_digit_char(text[p])) ++p;
                int day = 0;
                if (p > d_start && (p == text.size() || !is_digit_char(text[p])) &&
                    parse_int_digits(text.substr(d_start, p - d_start), day) &&
                    valid_ymd(year, month, day)) {
                    int hh = 0, mm = 0, ss = 0;
                    bool has_time = false, has_sec = false;
                    try_parse_trailing_time(text, p, hh, mm, ss, has_time, has_sec);
                    return format_date_iso(year, month, day, hh, mm, ss, has_time, has_sec);
                }
            }
        }
    }
    return {};
}

std::string find_english_month_date(std::string_view text) {
    std::size_t i = 0U;
    while (i < text.size()) {
        if (std::isalpha(static_cast<unsigned char>(text[i])) == 0) {
            ++i;
            continue;
        }
        const std::size_t start = i;
        while (i < text.size() && std::isalpha(static_cast<unsigned char>(text[i])) != 0) {
            ++i;
        }
        const int month = parse_english_month(text.substr(start, i - start));
        if (month == 0) {
            continue;
        }
        std::size_t p = i;
        if (p < text.size() && text[p] == '.') {
            ++p;
        }
        while (p < text.size() && text[p] == ' ') {
            ++p;
        }
        const std::size_t d_start = p;
        if (d_start + 4U <= text.size() && text.size() <= 48U &&
            is_digit_char(text[d_start]) && is_digit_char(text[d_start + 1U]) &&
            is_digit_char(text[d_start + 2U]) && is_digit_char(text[d_start + 3U]) &&
            (d_start + 4U == text.size() || !is_digit_char(text[d_start + 4U]))) {
            int year = 0;
            if (parse_int_digits(text.substr(d_start, 4U), year) && year >= 1990 && year <= 2099) {
                char buf[16]{};
                std::snprintf(buf, sizeof(buf), "%04d-%02d", year, month);
                return std::string(buf);
            }
        }
        while (p < text.size() && p - d_start < 2U && is_digit_char(text[p])) {
            ++p;
        }
        int day = 0;
        if (p > d_start && parse_int_digits(text.substr(d_start, p - d_start), day)) {
            if (p + 2U <= text.size() &&
                (ascii_iequals(text.substr(p, 2U), "st") ||
                 ascii_iequals(text.substr(p, 2U), "nd") ||
                 ascii_iequals(text.substr(p, 2U), "rd") ||
                 ascii_iequals(text.substr(p, 2U), "th"))) {
                p += 2U;
            }
            while (p < text.size() && (text[p] == ',' || text[p] == ' ')) {
                ++p;
            }
            if (p + 4U <= text.size() && is_digit_char(text[p]) && is_digit_char(text[p + 1U]) &&
                is_digit_char(text[p + 2U]) && is_digit_char(text[p + 3U])) {
                int year = 0;
                if (parse_int_digits(text.substr(p, 4U), year) && valid_ymd(year, month, day)) {
                    return format_date_iso(year, month, day, 0, 0, 0, false, false);
                }
            }
        }

        if (start >= 2U) {
            std::size_t b = start;
            while (b > 0U && text[b - 1U] == ' ') {
                --b;
            }
            const std::size_t d_end = b;
            while (b > 0U && d_end - b < 2U && is_digit_char(text[b - 1U])) {
                --b;
            }
            int day_before = 0;
            if (d_end > b && (b == 0U || !is_digit_char(text[b - 1U])) &&
                parse_int_digits(text.substr(b, d_end - b), day_before)) {
                std::size_t yp = i;
                if (yp < text.size() && text[yp] == '.') ++yp;
                while (yp < text.size() && (text[yp] == ',' || text[yp] == ' ')) ++yp;
                if (yp + 4U <= text.size() && is_digit_char(text[yp]) &&
                    is_digit_char(text[yp + 1U]) && is_digit_char(text[yp + 2U]) &&
                    is_digit_char(text[yp + 3U])) {
                    int year = 0;
                    if (parse_int_digits(text.substr(yp, 4U), year) &&
                        valid_ymd(year, month, day_before)) {
                        return format_date_iso(year, month, day_before, 0, 0, 0, false, false);
                    }
                }
            }
        }
    }
    return {};
}

std::string trim_author_edges(std::string_view raw) {
    std::string_view s = sentinel::trim_ascii(raw);
    auto strip_leading = [&]() -> bool {
        if (s.empty()) return false;
        const char ch = s.front();
        if (ch == ':' || ch == '/' || ch == '-' || ch == '|' || ch == ',' || ch == ';') {
            s.remove_prefix(1U);
            s = sentinel::trim_ascii(s);
            return true;
        }
        static constexpr std::array<std::string_view, 9> kUtf8Lead{
            "\xEF\xBC\x9A", "\xEF\xBC\x8C", "\xEF\xBC\x9B", "\xE3\x80\x81",
            "\xE3\x80\x82", "\xE3\x80\x80", "\xC2\xB7", "\xE2\x80\x94", "\xE2\x80\x93",
        };
        for (const auto p : kUtf8Lead) {
            if (s.size() >= p.size() && s.substr(0U, p.size()) == p) {
                s.remove_prefix(p.size());
                s = sentinel::trim_ascii(s);
                return true;
            }
        }
        return false;
    };
    auto strip_trailing = [&]() -> bool {
        if (s.empty()) return false;
        const char ch = s.back();
        if (ch == ':' || ch == '/' || ch == '-' || ch == '|' || ch == ',' || ch == ';') {
            s.remove_suffix(1U);
            s = sentinel::trim_ascii(s);
            return true;
        }
        static constexpr std::array<std::string_view, 9> kUtf8Trail{
            "\xEF\xBC\x9A", "\xEF\xBC\x8C", "\xEF\xBC\x9B", "\xE3\x80\x81",
            "\xE3\x80\x82", "\xE3\x80\x80", "\xC2\xB7", "\xE2\x80\x94", "\xE2\x80\x93",
        };
        for (const auto p : kUtf8Trail) {
            if (s.size() >= p.size() && s.substr(s.size() - p.size()) == p) {
                s.remove_suffix(p.size());
                s = sentinel::trim_ascii(s);
                return true;
            }
        }
        return false;
    };
    while (strip_leading()) {}
    while (strip_trailing()) {}
    return std::string(s);
}

std::string clip_author_tail(std::string_view raw) {
    std::size_t end = raw.size();
    auto clip_at = [&](std::size_t pos) {
        if (pos != std::string_view::npos && pos < end) {
            end = pos;
        }
    };

    static constexpr std::array<std::string_view, 15> kHardSeps{
        "|", "\xC2\xB7", "\xE2\x80\xA2", "\xE2\x80\x94", "\xE2\x80\x93",
        "  ", "\xE3\x80\x80", "\n", "\t", "(", "\xEF\xBC\x88", "[", "\xE3\x80\x90", ";", "\xEF\xBC\x9B",
    };
    for (const auto sep : kHardSeps) {
        clip_at(raw.find(sep));
    }

    static constexpr std::array<std::string_view, 16> kCjkStop{
        "\xE8\xB4\xA3\xE4\xBB\xBB\xE7\xBC\x96\xE8\xBE\x91",
        "\xE8\xB4\xA3\xE7\xBC\x96",
        "\xE7\xBC\x96\xE8\xBE\x91",
        "\xE6\xA0\xA1\xE5\xAF\xB9",
        "\xE5\xAE\xA1\xE6\xA0\xB8",
        "\xE6\x9D\xA5\xE6\xBA\x90",
        "\xE8\xAF\x84\xE8\xAE\xBA",
        "\xE9\x98\x85\xE8\xAF\xBB",
        "\xE5\xAD\x97\xE5\x8F\xB7",
        "\xE6\x94\xB6\xE8\x97\x8F",
        "\xE5\x88\x86\xE4\xBA\xAB",
        "\xE5\x85\xB3\xE6\xB3\xA8",
        "\xE5\x8F\x91\xE5\xB8\x83",
        "\xE6\x9B\xB4\xE6\x96\xB0",
        "\xE6\x97\xB6\xE9\x97\xB4",
        "\xE6\x91\x84\xE5\xBD\xB1",
    };
    for (const auto stop : kCjkStop) {
        clip_at(raw.find(stop));
    }

    static constexpr std::array<std::string_view, 11> kEnStop{
        " published", " updated", " posted", " edited", " modified",
        " comments", " share", " follow", " photo", " on ", " at ",
    };
    for (const auto stop : kEnStop) {
        clip_at(find_ci(raw, stop));
    }

    for (std::size_t i = 0U; i + 4U <= end; ++i) {
        if ((raw[i] == '1' && raw[i + 1U] == '9' && is_digit_char(raw[i + 2U]) && is_digit_char(raw[i + 3U])) ||
            (raw[i] == '2' && raw[i + 1U] == '0' && is_digit_char(raw[i + 2U]) && is_digit_char(raw[i + 3U]))) {
            clip_at(i);
            break;
        }
    }

    return trim_author_edges(raw.substr(0U, end));
}

bool is_valid_author_candidate(std::string_view cand, bool english_by_cue) noexcept {
    if (cand.empty() || cand.size() > 80U) {
        return false;
    }
    if (find_ci(cand, "http://") != std::string_view::npos ||
        find_ci(cand, "https://") != std::string_view::npos) {
        return false;
    }
    bool has_alpha_or_cjk = false;
    std::size_t words = 0U;
    bool in_word = false;
    for (std::size_t i = 0U; i < cand.size(); ++i) {
        const auto ch = static_cast<unsigned char>(cand[i]);
        if (ch >= 0x80U) {
            has_alpha_or_cjk = true;
            in_word = false;
        } else if (std::isalpha(ch) != 0) {
            has_alpha_or_cjk = true;
            if (!in_word) {
                ++words;
                in_word = true;
            }
        } else if (ch == ' ' || ch == '\t') {
            in_word = false;
        }
    }
    if (!has_alpha_or_cjk) {
        return false;
    }
    if (english_by_cue && words > 7U) {
        return false;
    }
    return true;
}

bool is_forbidden_by_prefix(std::string_view text, std::size_t by_pos) noexcept {
    static constexpr std::array<std::string_view, 8> kBadPrev{
        "powered ", "photo ", "image ", "copyright ", "sponsored ", "hosted ", "built ", "made ",
    };
    for (const auto bp : kBadPrev) {
        if (by_pos >= bp.size() && ascii_iequals(text.substr(by_pos - bp.size(), bp.size()), bp)) {
            return true;
        }
    }
    return false;
}

}

bool has_date_pattern(std::string_view text) noexcept {
    if (text.size() < 8U) {
        return false;
    }
    if (!find_numeric_or_cjk_date(text).empty()) {
        return true;
    }
    return !find_english_month_date(text).empty();
}

bool has_byline_cue(std::string_view text) noexcept {
    static constexpr std::array<std::string_view, 9> kCjkCues{
        "\xE4\xBD\x9C\xE8\x80\x85",
        "\xE6\x92\xB0\xE6\x96\x87",
        "\xE8\xAE\xB0\xE8\x80\x85",
        "\xE6\x96\x87/",
        "\xE6\x96\x87\xEF\xBC\x9A",
        "\xE8\xB4\xA3\xE7\xBC\x96",
        "\xE8\xB4\xA3\xE4\xBB\xBB\xE7\xBC\x96\xE8\xBE\x91",
        "\xE6\x9D\xA5\xE6\xBA\x90\xEF\xBC\x9A",
        "\xE6\x9D\xA5\xE6\xBA\x90:",
    };
    for (const auto cue : kCjkCues) {
        if (text.find(cue) != std::string_view::npos) {
            return true;
        }
    }
    static constexpr std::array<std::string_view, 5> kEnCues{
        "written by ", "author:", "reported by ", "story by ", "published ",
    };
    for (const auto cue : kEnCues) {
        if (find_ci(text, cue) != std::string_view::npos) {
            return true;
        }
    }
    const std::size_t by_pos = find_ci(text, "by ");
    if (by_pos != std::string_view::npos &&
        (by_pos == 0U || std::isalpha(static_cast<unsigned char>(text[by_pos - 1U])) == 0) &&
        !is_forbidden_by_prefix(text, by_pos) &&
        text.size() <= 220U) {
        return true;
    }
    return false;
}

bool has_tail_boiler_cue(std::string_view text) noexcept {
    static constexpr std::array<std::string_view, 12> kCjkTail{
        "\xE7\x9B\xB8\xE5\x85\xB3\xE9\x98\x85\xE8\xAF\xBB",
        "\xE5\xBB\xB6\xE4\xBC\xB8\xE9\x98\x85\xE8\xAF\xBB",
        "\xE6\x8E\xA8\xE8\x8D\x90\xE9\x98\x85\xE8\xAF\xBB",
        "\xE7\x89\x88\xE6\x9D\x83\xE5\xA3\xB0\xE6\x98\x8E",
        "\xE8\xAF\x84\xE8\xAE\xBA\xE5\x8C\xBA",
        "\xE7\x83\xAD\xE9\x97\xA8\xE8\xAF\x84\xE8\xAE\xBA",
        "\xE7\x8C\x9C\xE4\xBD\xA0\xE5\x96\x9C\xE6\xAC\xA2",
        "\xE6\x9C\xAA\xE7\xBB\x8F\xE6\x8E\x88\xE6\x9D\x83\xE7\xA6\x81\xE6\xAD\xA2\xE8\xBD\xAC\xE8\xBD\xBD",
        "\xE5\x85\x8D\xE8\xB4\xA3\xE5\xA3\xB0\xE6\x98\x8E",
        "\xE8\xBF\x94\xE5\x9B\x9E\xE9\xA6\x96\xE9\xA1\xB5",
        "\xE6\x89\xAB\xE7\xA0\x81\xE5\x85\xB3\xE6\xB3\xA8",
        "\xE7\x82\xB9\xE5\x87\xBB\xE6\x9F\xA5\xE7\x9C\x8B\xE6\x9B\xB4\xE5\xA4\x9A",
    };
    for (const auto cue : kCjkTail) {
        if (text.find(cue) != std::string_view::npos) {
            return true;
        }
    }
    static constexpr std::array<std::string_view, 12> kEnTail{
        "related articles",
        "related posts",
        "recommended for you",
        "more from ",
        "all rights reserved",
        "leave a comment",
        "comments (",
        "subscribe to our newsletter",
        "sign up for our newsletter",
        "privacy policy",
        "terms of service",
        "cookie policy",
    };
    for (const auto cue : kEnTail) {
        if (find_ci(text, cue) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

std::string normalize_date_string(std::string_view text) {
    std::string d = find_numeric_or_cjk_date(text);
    if (!d.empty()) {
        return d;
    }
    d = find_english_month_date(text);
    if (!d.empty()) {
        return d;
    }
    const std::string_view t = sentinel::trim_ascii(text);
    if (t.size() == 7U && t[4] == '-' &&
        is_digit_char(t[0]) && is_digit_char(t[1]) && is_digit_char(t[2]) && is_digit_char(t[3]) &&
        is_digit_char(t[5]) && is_digit_char(t[6])) {
        int y = 0;
        int m = 0;
        if (parse_int_digits(t.substr(0U, 4U), y) && parse_int_digits(t.substr(5U, 2U), m) &&
            y >= 1990 && y <= 2099 && m >= 1 && m <= 12) {
            return std::string(t);
        }
    }
    return {};
}

BylineExtraction extract_byline_spans(std::string_view text) {
    BylineExtraction out;
    if (text.empty()) {
        return out;
    }

    out.published_at = normalize_date_string(text);

    static constexpr std::array<std::string_view, 14> kCjkAuthorCues{
        "\xE4\xBD\x9C\xE8\x80\x85\xEF\xBC\x9A",
        "\xE4\xBD\x9C\xE8\x80\x85:",
        "\xE4\xBD\x9C\xE8\x80\x85 ",
        "\xE6\x92\xB0\xE6\x96\x87\xEF\xBC\x9A",
        "\xE6\x92\xB0\xE6\x96\x87:",
        "\xE6\x92\xB0\xE6\x96\x87/",
        "\xE6\x92\xB0\xE6\x96\x87 ",
        "\xE6\x96\x87/",
        "\xE6\x96\x87\xEF\xBC\x9A",
        "\xE6\x96\x87:",
        "\xE6\x9C\xAC\xE6\x8A\xA5\xE8\xAE\xB0\xE8\x80\x85\xEF\xBC\x9A",
        "\xE6\x9C\xAC\xE6\x8A\xA5\xE8\xAE\xB0\xE8\x80\x85 ",
        "\xE8\xAE\xB0\xE8\x80\x85\xEF\xBC\x9A",
        "\xE8\xAE\xB0\xE8\x80\x85 ",
    };
    for (const auto cue : kCjkAuthorCues) {
        const std::size_t pos = text.find(cue);
        if (pos == std::string_view::npos) {
            continue;
        }
        const std::string cand = clip_author_tail(text.substr(pos + cue.size()));
        if (is_valid_author_candidate(cand, false)) {
            out.author = cand;
            out.confidence += 0.55F;
            break;
        }
    }

    if (out.author.empty()) {
        static constexpr std::array<std::string_view, 5> kEnAuthorCues{
            "written by ", "reported by ", "story by ", "author:", "by ",
        };
        for (const auto cue : kEnAuthorCues) {
            std::size_t search_from = 0U;
            while (search_from < text.size()) {
                const std::size_t pos = find_ci(text, cue, search_from);
                if (pos == std::string_view::npos) {
                    break;
                }
                search_from = pos + 1U;
                if (pos > 0U && std::isalpha(static_cast<unsigned char>(text[pos - 1U])) != 0) {
                    continue;
                }
                const bool is_by = (cue == "by ");
                if (is_by && is_forbidden_by_prefix(text, pos)) {
                    continue;
                }
                const std::string cand = clip_author_tail(text.substr(pos + cue.size()));
                if (is_valid_author_candidate(cand, is_by)) {
                    out.author = cand;
                    out.confidence += is_by ? 0.50F : 0.55F;
                    break;
                }
            }
            if (!out.author.empty()) {
                break;
            }
        }
    }

    if (!out.published_at.empty()) {
        out.confidence += 0.35F;
    }
    if ((!out.author.empty() || !out.published_at.empty()) && text.size() <= 240U) {
        out.confidence += 0.10F;
    }
    out.confidence = std::min(out.confidence, 1.0F);
    return out;
}

}

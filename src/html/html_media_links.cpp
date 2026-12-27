#include "sentinel/html/html_media_links.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "sentinel/html/html_parser.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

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

bool contains_ascii_word_ci(std::string_view haystack, std::string_view word) noexcept {
    if (word.empty() || word.size() > haystack.size()) {
        return false;
    }
    for (std::size_t i = 0U; i + word.size() <= haystack.size(); ++i) {
        if (!ascii_iequals(haystack.substr(i, word.size()), word)) {
            continue;
        }
        const bool left_ok = (i == 0U) ||
            (std::isalnum(static_cast<unsigned char>(haystack[i - 1U])) == 0);
        const std::size_t end = i + word.size();
        const bool right_ok = (end == haystack.size()) ||
            (std::isalnum(static_cast<unsigned char>(haystack[end])) == 0);
        if (left_ok && right_ok) {
            return true;
        }
    }
    return false;
}

bool has_url_scheme(std::string_view s, std::size_t& colon_pos) noexcept {
    if (s.empty() || std::isalpha(static_cast<unsigned char>(s[0])) == 0) {
        return false;
    }
    for (std::size_t i = 1U; i < s.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[i]);
        if (ch == ':') {
            colon_pos = i;
            return true;
        }
        if (std::isalnum(ch) == 0 && ch != '+' && ch != '-' && ch != '.') {
            return false;
        }
    }
    return false;
}

struct ParsedHttpUrl {
    std::string scheme{};
    std::string authority{};
    std::string path{};
    bool valid{false};
};

ParsedHttpUrl parse_http_base(std::string_view url) {
    ParsedHttpUrl out;
    const std::string_view trimmed = sentinel::trim_ascii(url);
    std::size_t colon = 0U;
    if (!has_url_scheme(trimmed, colon)) {
        return out;
    }
    const std::string scheme = sentinel::to_lower_ascii(trimmed.substr(0U, colon));
    if ((scheme != "http" && scheme != "https") ||
        colon + 3U > trimmed.size() ||
        trimmed.substr(colon, 3U) != "://") {
        return out;
    }
    const std::size_t auth_start = colon + 3U;
    std::size_t auth_end = trimmed.find_first_of("/?#", auth_start);
    if (auth_end == std::string_view::npos) {
        auth_end = trimmed.size();
    }
    if (auth_end == auth_start) {
        return out;
    }
    out.scheme = scheme;
    out.authority = std::string(trimmed.substr(auth_start, auth_end - auth_start));
    if (auth_end < trimmed.size() && trimmed[auth_end] == '/') {
        const std::size_t path_end = trimmed.find_first_of("?#", auth_end);
        out.path = std::string(
            trimmed.substr(auth_end, (path_end == std::string_view::npos) ? std::string_view::npos : (path_end - auth_end)));
    } else {
        out.path = "/";
    }
    out.valid = true;
    return out;
}

std::string normalize_dot_segments(std::string_view raw_path) {
    if (raw_path.empty()) {
        return "/";
    }
    std::string input(raw_path);
    std::string out;
    out.reserve(input.size() + 1U);
    while (!input.empty()) {
        if (input.starts_with("../")) {
            input.erase(0U, 3U);
        } else if (input.starts_with("./")) {
            input.erase(0U, 2U);
        } else if (input.starts_with("/./")) {
            input.replace(0U, 3U, "/");
        } else if (input == "/.") {
            input = "/";
        } else if (input.starts_with("/../")) {
            input.replace(0U, 4U, "/");
            const std::size_t slash = out.rfind('/');
            if (slash != std::string::npos) {
                out.erase(slash);
            } else {
                out.clear();
            }
        } else if (input == "/..") {
            input = "/";
            const std::size_t slash = out.rfind('/');
            if (slash != std::string::npos) {
                out.erase(slash);
            } else {
                out.clear();
            }
        } else if (input == "." || input == "..") {
            input.clear();
        } else {
            const std::size_t search_from = (input[0] == '/') ? 1U : 0U;
            const std::size_t next_slash = input.find('/', search_from);
            if (next_slash == std::string::npos) {
                out.append(input);
                input.clear();
            } else {
                out.append(input, 0U, next_slash);
                input.erase(0U, next_slash);
            }
        }
    }
    if (out.empty()) {
        return "/";
    }
    return out;
}

bool has_apk_extension(std::string_view raw_url) noexcept {
    const std::string_view trimmed = sentinel::trim_ascii(raw_url);
    const std::size_t cut = trimmed.find_first_of("?#");
    const std::string_view path = (cut == std::string_view::npos) ? trimmed : trimmed.substr(0U, cut);
    return path.size() >= 4U && ascii_iequals(path.substr(path.size() - 4U), ".apk");
}

bool contains_apk_token(std::string_view haystack) noexcept {
    if (haystack.size() < 4U) {
        return false;
    }
    for (std::size_t i = 0U; i + 4U <= haystack.size(); ++i) {
        if (!ascii_iequals(haystack.substr(i, 4U), ".apk")) {
            continue;
        }
        const std::size_t end = i + 4U;
        if (end == haystack.size() ||
            std::isalnum(static_cast<unsigned char>(haystack[end])) == 0) {
            return true;
        }
    }
    return false;
}

bool has_toc_path_cue(std::string_view raw_href) noexcept {
    const std::string_view trimmed = sentinel::trim_ascii(raw_href);
    if (trimmed.empty()) {
        return false;
    }
    const std::size_t cut = trimmed.find_first_of("?#");
    std::string_view path = (cut == std::string_view::npos) ? trimmed : trimmed.substr(0U, cut);
    while (path.size() > 1U && path.back() == '/') {
        path.remove_suffix(1U);
    }
    const std::size_t slash = path.rfind('/');
    const std::string_view last_seg =
        (slash == std::string_view::npos) ? path : path.substr(slash + 1U);
    return ascii_iequals(last_seg, "contents");
}

std::uint32_t parse_dimension_attr(std::string_view raw) noexcept {
    const std::string_view trimmed = sentinel::trim_ascii(raw);
    if (trimmed.empty()) {
        return 0U;
    }
    std::size_t end = 0U;
    while (end < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[end])) != 0) {
        ++end;
    }
    if (end == 0U) {
        return 0U;
    }
    std::uint32_t val = 0U;
    const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + end, val);
    if (ec != std::errc{} || ptr != trimmed.data() + end) {
        return 0U;
    }
    return val;
}

bool starts_with_data_image_ci(std::string_view raw) noexcept {
    const std::string_view t = sentinel::trim_ascii(raw);
    return t.size() >= 11U && ascii_iequals(t.substr(0U, 11U), "data:image/");
}

std::string strip_fragment(std::string_view s) {
    const std::size_t hash = s.find('#');
    return std::string((hash == std::string_view::npos) ? s : s.substr(0U, hash));
}

}

std::string resolve_html_url(std::string_view base_url, std::string_view raw_ref) {
    std::string decoded = decode_html_entities(raw_ref);
    std::string_view ref = sentinel::trim_ascii(decoded);
    if (ref.empty() || ref.front() == '#') {
        return {};
    }
    for (const unsigned char ch : ref) {
        if (ch < 0x20U || ch == 0x7FU) {
            return {};
        }
    }

    const std::string ref_no_frag = strip_fragment(ref);
    ref = sentinel::trim_ascii(ref_no_frag);
    if (ref.empty()) {
        return {};
    }

    std::size_t colon = 0U;
    if (has_url_scheme(ref, colon)) {
        const std::string scheme = sentinel::to_lower_ascii(ref.substr(0U, colon));
        if (scheme != "http" && scheme != "https") {
            return {};
        }
        if (colon + 3U > ref.size() || ref.substr(colon, 3U) != "://") {
            return {};
        }
        const std::size_t auth_start = colon + 3U;
        const std::size_t auth_end = ref.find_first_of("/?", auth_start);
        if (auth_end == auth_start) {
            return {};
        }
        if (auth_end == std::string_view::npos) {
            return scheme + "://" + std::string(ref.substr(auth_start));
        }
        const std::string_view authority = ref.substr(auth_start, auth_end - auth_start);
        const std::string_view rest = ref.substr(auth_end);
        const std::size_t qpos = rest.find('?');
        const std::string_view path_part =
            (qpos == std::string_view::npos) ? rest : rest.substr(0U, qpos);
        const std::string_view query_part =
            (qpos == std::string_view::npos) ? std::string_view{} : rest.substr(qpos);
        return scheme + "://" + std::string(authority) + normalize_dot_segments(path_part) +
               std::string(query_part);
    }

    const ParsedHttpUrl base = parse_http_base(base_url);

    if (ref.size() >= 2U && ref[0] == '/' && ref[1] == '/') {
        const std::string scheme = base.valid ? base.scheme : std::string("https");
        const std::string_view tail = ref.substr(2U);
        const std::size_t auth_end = tail.find_first_of("/?");
        if (auth_end == 0U || tail.empty()) {
            return {};
        }
        if (auth_end == std::string_view::npos) {
            return scheme + "://" + std::string(tail);
        }
        const std::string_view authority = tail.substr(0U, auth_end);
        const std::string_view rest = tail.substr(auth_end);
        const std::size_t qpos = rest.find('?');
        const std::string_view path_part =
            (qpos == std::string_view::npos) ? rest : rest.substr(0U, qpos);
        const std::string_view query_part =
            (qpos == std::string_view::npos) ? std::string_view{} : rest.substr(qpos);
        return scheme + "://" + std::string(authority) + normalize_dot_segments(path_part) +
               std::string(query_part);
    }

    if (!base.valid) {
        return {};
    }

    if (ref.front() == '?') {
        return base.scheme + "://" + base.authority + normalize_dot_segments(base.path) +
               std::string(ref);
    }

    const std::size_t qpos = ref.find('?');
    const std::string_view path_part =
        (qpos == std::string_view::npos) ? ref : ref.substr(0U, qpos);
    const std::string_view query_part =
        (qpos == std::string_view::npos) ? std::string_view{} : ref.substr(qpos);

    if (path_part.front() == '/') {
        return base.scheme + "://" + base.authority + normalize_dot_segments(path_part) +
               std::string(query_part);
    }

    std::string merged;
    const std::size_t last_slash = base.path.rfind('/');
    if (last_slash != std::string::npos) {
        merged.assign(base.path.data(), last_slash + 1U);
    } else {
        merged = "/";
    }
    merged.append(path_part);
    return base.scheme + "://" + base.authority + normalize_dot_segments(merged) +
           std::string(query_part);
}

std::string select_best_srcset_candidate(std::string_view srcset) {
    if (srcset.empty()) {
        return {};
    }
    const std::string decoded = decode_html_entities(srcset);
    std::string_view s(decoded);

    struct Candidate {
        std::string url{};
        double score{1.0};
        bool has_width{false};
        bool is_data{false};
    };
    std::vector<Candidate> cands;

    std::size_t i = 0U;
    while (i < s.size()) {
        while (i < s.size() && (std::isspace(static_cast<unsigned char>(s[i])) != 0 || s[i] == ',')) {
            ++i;
        }
        if (i >= s.size()) {
            break;
        }
        const std::size_t url_start = i;
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])) == 0) {
            ++i;
        }
        std::string_view url = s.substr(url_start, i - url_start);
        bool ended_with_comma = false;
        while (!url.empty() && url.back() == ',') {
            url.remove_suffix(1U);
            ended_with_comma = true;
        }
        double score = 1.0;
        bool has_width = false;
        if (!ended_with_comma) {
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])) != 0) {
                ++i;
            }
            const std::size_t desc_start = i;
            int paren_depth = 0;
            while (i < s.size()) {
                if (s[i] == '(') {
                    ++paren_depth;
                } else if (s[i] == ')' && paren_depth > 0) {
                    --paren_depth;
                } else if (s[i] == ',' && paren_depth == 0) {
                    break;
                }
                ++i;
            }
            const std::string_view desc = sentinel::trim_ascii(s.substr(desc_start, i - desc_start));
            if (i < s.size() && s[i] == ',') {
                ++i;
            }
            if (!desc.empty()) {
                const char unit = static_cast<char>(std::tolower(static_cast<unsigned char>(desc.back())));
                if (unit == 'w' || unit == 'x') {
                    std::string num_str(desc.substr(0U, desc.size() - 1U));
                    char* endptr = nullptr;
                    const double val = std::strtod(num_str.c_str(), &endptr);
                    if (endptr != num_str.c_str() && val > 0.0) {
                        score = val;
                        has_width = (unit == 'w');
                    }
                }
            }
        }
        if (!url.empty()) {
            Candidate c;
            c.url = std::string(url);
            c.score = score;
            c.has_width = has_width;
            c.is_data = starts_with_data_image_ci(url);
            cands.push_back(std::move(c));
        }
    }

    if (cands.empty()) {
        return {};
    }
    const auto best_it = std::max_element(
        cands.begin(),
        cands.end(),
        [](const Candidate& a, const Candidate& b) {
            if (a.is_data != b.is_data) {
                return a.is_data;
            }
            if (a.has_width != b.has_width) {
                return !a.has_width && b.has_width;
            }
            return a.score < b.score;
        });
    return best_it->url;
}

bool is_placeholder_or_tracker_image_url(
    std::string_view raw_ref,
    std::uint32_t width,
    std::uint32_t height) noexcept {
    if (width == 1U && height == 1U) {
        return true;
    }
    const std::string_view trimmed = sentinel::trim_ascii(raw_ref);
    if (trimmed.empty() || starts_with_data_image_ci(trimmed)) {
        return true;
    }
    static constexpr std::array<std::string_view, 11> kPlaceholders{
        "spacer.gif",
        "blank.gif",
        "pixel.gif",
        "pixel.png",
        "1x1.gif",
        "1x1.png",
        "transparent.gif",
        "loading.gif",
        "placeholder.gif",
        "grey.gif",
        "gray.gif",
    };
    for (const auto p : kPlaceholders) {
        if (contains_ci(trimmed, p)) {
            return true;
        }
    }
    return false;
}

bool has_image_or_link_ad_hint(
    std::string_view cls,
    std::string_view id,
    std::string_view rel,
    std::string_view href_or_src,
    std::string_view text) noexcept {
    static constexpr std::array<std::string_view, 13> kAttrTokenHints{
        "ad",
        "ads",
        "advert",
        "advertisement",
        "adserver",
        "doubleclick",
        "googlesyndication",
        "banner-ad",
        "popunder",
        "sponsor",
        "sponsored",
        "promo",
        "affiliate",
    };
    for (const auto h : kAttrTokenHints) {
        if (contains_ascii_word_ci(cls, h) || contains_ascii_word_ci(id, h) ||
            contains_ascii_word_ci(rel, h) || contains_ascii_word_ci(href_or_src, h)) {
            return true;
        }
    }
    if (has_apk_extension(href_or_src)) {
        return true;
    }
    static constexpr std::array<std::string_view, 4> kAttrCjkHints{
        "\xE4\xB8\x8B\xE8\xBD\xBD" "app",
        "\xE6\x9E\x81\xE9\x80\x9F\xE7\x89\x88",
        "\xE9\xA2\x86\xE7\xBA\xA2\xE5\x8C\x85",
        "\xE7\x82\xB9\xE5\x87\xBB\xE5\xAE\x89\xE8\xA3\x85",
    };
    for (const auto h : kAttrCjkHints) {
        if (contains_ci(cls, h) || contains_ci(id, h) || contains_ci(rel, h) ||
            contains_ci(href_or_src, h)) {
            return true;
        }
    }
    if (contains_ascii_word_ci(text, "sponsored") ||
        contains_ascii_word_ci(text, "download app") ||
        contains_apk_token(text)) {
        return true;
    }
    static constexpr std::array<std::string_view, 6> kTextCjkHints{
        "\xE4\xB8\x8B\xE8\xBD\xBD" "app",
        "\xE4\xB8\x8B\xE8\xBD\xBD\xE5\xAE\xA2\xE6\x88\xB7\xE7\xAB\xAF",
        "\xE6\x9E\x81\xE9\x80\x9F\xE7\x89\x88",
        "\xE9\xA2\x86\xE7\xBA\xA2\xE5\x8C\x85",
        "\xE7\x82\xB9\xE5\x87\xBB\xE5\xAE\x89\xE8\xA3\x85",
        "\xE7\xAB\x8B\xE5\x8D\xB3\xE4\xB8\x8B\xE8\xBD\xBD",
    };
    for (const auto h : kTextCjkHints) {
        if (contains_ci(text, h)) {
            return true;
        }
    }
    return false;
}

void classify_link_navigation_cues(
    std::string_view text,
    std::string_view rel,
    bool& is_prev,
    bool& is_next,
    bool& is_toc,
    std::string_view href) noexcept {
    is_prev = false;
    is_next = false;
    is_toc = false;

    if (contains_ascii_word_ci(rel, "prev") || contains_ascii_word_ci(rel, "previous")) {
        is_prev = true;
    }
    if (contains_ascii_word_ci(rel, "next")) {
        is_next = true;
    }
    if (contains_ascii_word_ci(rel, "contents") || contains_ascii_word_ci(rel, "index") ||
        contains_ascii_word_ci(rel, "toc") || has_toc_path_cue(href)) {
        is_toc = true;
    }

    if (text.size() > 80U) {
        return;
    }

    static constexpr std::array<std::string_view, 5> kPrevZh{
        "\xE4\xB8\x8A\xE4\xB8\x80\xE7\xAB\xA0",
        "\xE4\xB8\x8A\xE4\xB8\x80\xE9\xA1\xB5",
        "\xE4\xB8\x8A\xE4\xB8\x80\xE8\xAF\x9D",
        "\xE4\xB8\x8A\xE4\xB8\x80\xE8\x8A\x82",
        "\xE4\xB8\x8A\xE4\xB8\x80\xE7\xAF\x87",
    };
    static constexpr std::array<std::string_view, 5> kNextZh{
        "\xE4\xB8\x8B\xE4\xB8\x80\xE7\xAB\xA0",
        "\xE4\xB8\x8B\xE4\xB8\x80\xE9\xA1\xB5",
        "\xE4\xB8\x8B\xE4\xB8\x80\xE8\xAF\x9D",
        "\xE4\xB8\x8B\xE4\xB8\x80\xE8\x8A\x82",
        "\xE4\xB8\x8B\xE4\xB8\x80\xE7\xAF\x87",
    };
    static constexpr std::array<std::string_view, 5> kTocZh{
        "\xE7\x9B\xAE\xE5\xBD\x95",
        "\xE7\xAB\xA0\xE8\x8A\x82\xE7\x9B\xAE\xE5\xBD\x95",
        "\xE7\xAB\xA0\xE8\x8A\x82\xE5\x88\x97\xE8\xA1\xA8",
        "\xE8\xBF\x94\xE5\x9B\x9E\xE7\x9B\xAE\xE5\xBD\x95",
        "\xE5\x85\xA8\xE9\x83\xA8\xE7\xAB\xA0\xE8\x8A\x82",
    };

    for (const auto p : kPrevZh) {
        if (text.find(p) != std::string_view::npos) {
            is_prev = true;
            break;
        }
    }
    if (!is_prev && (contains_ascii_word_ci(text, "prev") || contains_ascii_word_ci(text, "previous"))) {
        is_prev = true;
    }

    for (const auto n : kNextZh) {
        if (text.find(n) != std::string_view::npos) {
            is_next = true;
            break;
        }
    }
    if (!is_next && contains_ascii_word_ci(text, "next")) {
        is_next = true;
    }

    for (const auto t : kTocZh) {
        if (text.find(t) != std::string_view::npos) {
            is_toc = true;
            break;
        }
    }
    if (!is_toc && (contains_ci(text, "table of contents") ||
                    contains_ascii_word_ci(text, "contents") ||
                    contains_ascii_word_ci(text, "index") ||
                    contains_ascii_word_ci(text, "toc"))) {
        is_toc = true;
    }
}

HtmlImage build_html_image(
    const RawImgAttrs& attrs,
    std::string_view effective_base_url,
    std::size_t raw_byte_offset,
    std::size_t raw_byte_end,
    std::uint16_t dom_depth,
    std::string dom_path,
    bool in_article,
    bool in_main,
    bool in_nav_aside,
    bool in_header_footer) {
    HtmlImage img;
    img.alt = decode_html_entities(sentinel::trim_ascii(attrs.alt));
    img.width = parse_dimension_attr(attrs.width);
    img.height = parse_dimension_attr(attrs.height);
    img.raw_byte_offset = raw_byte_offset;
    img.raw_byte_end = raw_byte_end;
    img.dom_depth = dom_depth;
    img.dom_path = std::move(dom_path);
    img.in_article_tag = in_article;
    img.in_main_tag = in_main;
    img.in_nav_or_aside = in_nav_aside;
    img.in_header_or_footer = in_header_footer;

    const std::string best_data_srcset = select_best_srcset_candidate(attrs.data_srcset);
    const std::string best_srcset = select_best_srcset_candidate(attrs.srcset);
    const std::string best_pic_srcset = select_best_srcset_candidate(attrs.picture_srcset);

    const std::array<std::pair<std::string_view, bool>, 11> candidates{{
        {attrs.data_original, true},
        {attrs.data_lazy_src, true},
        {attrs.data_src, true},
        {attrs.data_actualsrc, true},
        {attrs.data_echo, true},
        {attrs.data_url, true},
        {attrs.data_lazyload, true},
        {best_data_srcset, true},
        {best_srcset, false},
        {best_pic_srcset, false},
        {attrs.src, false},
    }};

    std::string chosen_raw{};
    bool chosen_lazy = false;
    bool chosen_placeholder = false;

    for (const auto& [cand, is_lazy] : candidates) {
        const std::string_view trimmed = sentinel::trim_ascii(cand);
        if (trimmed.empty()) {
            continue;
        }
        const bool is_ph = is_placeholder_or_tracker_image_url(trimmed, 0U, 0U);
        const std::string resolved = resolve_html_url(effective_base_url, trimmed);
        if (!resolved.empty() && !is_ph) {
            img.resolved_url = resolved;
            img.is_lazy_loaded = is_lazy;
            chosen_raw = std::string(trimmed);
            chosen_lazy = is_lazy;
            chosen_placeholder = false;
            break;
        }
        if (chosen_raw.empty()) {
            chosen_raw = std::string(trimmed);
            chosen_lazy = is_lazy;
            chosen_placeholder = is_ph || resolved.empty();
            if (!resolved.empty()) {
                img.resolved_url = resolved;
            }
        }
    }

    img.is_lazy_loaded = chosen_lazy && !img.resolved_url.empty();
    img.is_tracker_or_placeholder =
        (img.width == 1U && img.height == 1U) || chosen_placeholder || img.resolved_url.empty();
    img.has_ad_hint = has_image_or_link_ad_hint(
        attrs.cls,
        attrs.id,
        {},
        img.resolved_url.empty() ? std::string_view(chosen_raw) : std::string_view(img.resolved_url),
        img.alt);
    return img;
}

HtmlNavigation extract_document_navigation(const std::vector<HtmlLink>& links) {
    HtmlNavigation nav;
    for (const auto& lnk : links) {
        if (lnk.has_ad_hint || lnk.resolved_url.empty()) {
            continue;
        }
        if (lnk.is_prev_cue && nav.prev_url.empty()) {
            nav.prev_url = lnk.resolved_url;
        }
        if (lnk.is_next_cue && nav.next_url.empty()) {
            nav.next_url = lnk.resolved_url;
        }
        if (lnk.is_toc_cue && nav.toc_url.empty()) {
            nav.toc_url = lnk.resolved_url;
        }
    }
    return nav;
}

}

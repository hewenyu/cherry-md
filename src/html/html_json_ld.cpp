#include "sentinel/html/html_parser.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include "sentinel/upstream/auth.hpp"
#include "sentinel/upstream/json.hpp"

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

std::string clean_ld_string(std::string_view raw) {
    const std::string decoded = decode_html_entities(raw);
    std::string out;
    out.reserve(decoded.size());
    bool prev_space = false;
    for (const char ch : decoded) {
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
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

bool looks_like_url(std::string_view s) noexcept {
    return (s.size() >= 7U && ascii_iequals(s.substr(0U, 7U), "http://")) ||
           (s.size() >= 8U && ascii_iequals(s.substr(0U, 8U), "https://"));
}

bool is_article_ld_type(std::string_view raw_type) noexcept {
    std::string_view t = raw_type;
    const std::size_t slash = t.rfind('/');
    if (slash != std::string_view::npos) {
        t = t.substr(slash + 1U);
    }
    const std::size_t colon = t.rfind(':');
    if (colon != std::string_view::npos) {
        t = t.substr(colon + 1U);
    }
    static constexpr std::array<std::string_view, 12> kArticleTypes{
        "article",
        "newsarticle",
        "blogposting",
        "reportagenewsarticle",
        "analysisnewsarticle",
        "opinionnewsarticle",
        "scholarlyarticle",
        "techarticle",
        "liveblogposting",
        "socialmediaposting",
        "advertisercontentarticle",
        "satiricalarticle",
    };
    for (const auto k : kArticleTypes) {
        if (ascii_iequals(t, k)) {
            return true;
        }
    }
    return false;
}

bool is_product_ld_type(std::string_view raw_type) noexcept {
    std::string_view t = raw_type;
    const std::size_t slash = t.rfind('/');
    if (slash != std::string_view::npos) {
        t = t.substr(slash + 1U);
    }
    const std::size_t colon = t.rfind(':');
    if (colon != std::string_view::npos) {
        t = t.substr(colon + 1U);
    }
    return ascii_iequals(t, "product") || ascii_iequals(t, "offer") ||
           ascii_iequals(t, "aggregateoffer");
}

void classify_ld_type_value(const JsonValue& val, bool& is_article, bool& is_product) noexcept {
    if (val.is_string()) {
        const auto& s = val.as_string();
        if (is_article_ld_type(s)) {
            is_article = true;
        }
        if (is_product_ld_type(s)) {
            is_product = true;
        }
        return;
    }
    if (val.is_array()) {
        for (const auto& elem : val.as_array()) {
            if (elem.is_string()) {
                const auto& s = elem.as_string();
                if (is_article_ld_type(s)) {
                    is_article = true;
                }
                if (is_product_ld_type(s)) {
                    is_product = true;
                }
            }
        }
    }
}

std::string extract_ld_author(const JsonValue& val) {
    if (val.is_string()) {
        const std::string c = clean_ld_string(val.as_string());
        return looks_like_url(c) ? std::string{} : c;
    }
    if (val.is_object()) {
        if (const auto* name = val.find("name"); name != nullptr && name->is_string()) {
            const std::string c = clean_ld_string(name->as_string());
            if (!c.empty() && !looks_like_url(c)) {
                return c;
            }
        }
        if (const auto* alt = val.find("alternateName"); alt != nullptr && alt->is_string()) {
            const std::string c = clean_ld_string(alt->as_string());
            if (!c.empty() && !looks_like_url(c)) {
                return c;
            }
        }
        return {};
    }
    if (val.is_array()) {
        std::vector<std::string> names;
        for (const auto& elem : val.as_array()) {
            const std::string one = extract_ld_author(elem);
            if (!one.empty() &&
                std::find(names.begin(), names.end(), one) == names.end()) {
                names.push_back(one);
            }
            if (names.size() >= 4U) {
                break;
            }
        }
        std::string joined;
        for (std::size_t i = 0U; i < names.size(); ++i) {
            if (i > 0U) {
                joined.append(", ");
            }
            joined.append(names[i]);
        }
        return joined;
    }
    return {};
}

void walk_json_ld_node(const JsonValue& node, HtmlMetadata& meta, int depth) {
    if (depth > 16) {
        return;
    }
    if (node.is_array()) {
        for (const auto& elem : node.as_array()) {
            walk_json_ld_node(elem, meta, depth + 1);
        }
        return;
    }
    if (!node.is_object()) {
        return;
    }

    bool node_article = false;
    bool node_product = false;
    if (const auto* tv = node.find("@type"); tv != nullptr) {
        classify_ld_type_value(*tv, node_article, node_product);
    }
    if (node_article) {
        meta.has_json_ld_article = true;
    }
    if (node_product) {
        meta.has_json_ld_product = true;
    }

    std::string cleaned_headline;
    if (const auto* hl = node.find("headline"); hl != nullptr && hl->is_string()) {
        cleaned_headline = clean_ld_string(hl->as_string());
    }
    if (cleaned_headline.empty() && node_article) {
        if (const auto* nm = node.find("name"); nm != nullptr && nm->is_string()) {
            cleaned_headline = clean_ld_string(nm->as_string());
        }
    }
    if (!cleaned_headline.empty() &&
        (meta.json_ld_headline.empty() || (node_article && !meta.json_ld_headline_from_article))) {
        meta.json_ld_headline = std::move(cleaned_headline);
        meta.json_ld_headline_from_article = node_article;
    }

    std::string cleaned_author;
    if (const auto* auth = node.find("author"); auth != nullptr) {
        cleaned_author = extract_ld_author(*auth);
    }
    if (cleaned_author.empty()) {
        if (const auto* cr = node.find("creator"); cr != nullptr) {
            cleaned_author = extract_ld_author(*cr);
        }
    }
    if (!cleaned_author.empty() &&
        (meta.json_ld_author.empty() || (node_article && !meta.json_ld_author_from_article))) {
        meta.json_ld_author = std::move(cleaned_author);
        meta.json_ld_author_from_article = node_article;
    }

    std::string cleaned_date;
    if (const auto* pd = node.find("datePublished"); pd != nullptr && pd->is_string()) {
        cleaned_date = clean_ld_string(pd->as_string());
    }
    if (cleaned_date.empty()) {
        if (const auto* dc = node.find("dateCreated"); dc != nullptr && dc->is_string()) {
            cleaned_date = clean_ld_string(dc->as_string());
        }
    }
    if (!cleaned_date.empty() &&
        (meta.json_ld_published_at.empty() ||
         (node_article && !meta.json_ld_published_at_from_article))) {
        meta.json_ld_published_at = std::move(cleaned_date);
        meta.json_ld_published_at_from_article = node_article;
    }

    if (meta.site_name.empty()) {
        if (const auto* pub = node.find("publisher"); pub != nullptr && pub->is_object()) {
            if (const auto* pnm = pub->find("name"); pnm != nullptr && pnm->is_string()) {
                meta.site_name = clean_ld_string(pnm->as_string());
            }
        }
    }

    if (const auto* graph = node.find("@graph"); graph != nullptr) {
        walk_json_ld_node(*graph, meta, depth + 1);
    }
    if (const auto* main_ent = node.find("mainEntity"); main_ent != nullptr) {
        walk_json_ld_node(*main_ent, meta, depth + 1);
    }
}

std::string_view strip_json_ld_wrappers(std::string_view raw) noexcept {
    std::string_view s = sentinel::trim_ascii(raw);
    if (s.size() >= 4U && s.substr(0U, 4U) == "<!--") {
        s.remove_prefix(4U);
        const std::size_t end_c = s.rfind("-->");
        if (end_c != std::string_view::npos) {
            s = s.substr(0U, end_c);
        }
        s = sentinel::trim_ascii(s);
    }
    if (s.size() >= 9U && ascii_iequals(s.substr(0U, 9U), "<![cdata[")) {
        s.remove_prefix(9U);
        const std::size_t end_cd = s.rfind("]]>");
        if (end_cd != std::string_view::npos) {
            s = s.substr(0U, end_cd);
        }
        s = sentinel::trim_ascii(s);
    }
    return s;
}

}

void parse_json_ld_metadata(std::string_view raw_json, HtmlMetadata& meta) {
    meta.has_json_ld = true;
    const std::string_view cleaned = strip_json_ld_wrappers(raw_json);
    if (cleaned.empty()) {
        return;
    }
    auto parsed = sentinel::parse_json(cleaned);
    if (parsed) {
        walk_json_ld_node(parsed.value(), meta, 0);
    } else {
        if (contains_ci(cleaned, "\"Article\"") || contains_ci(cleaned, "\"NewsArticle\"") ||
            contains_ci(cleaned, "\"BlogPosting\"") || contains_ci(cleaned, "\"TechArticle\"")) {
            meta.has_json_ld_article = true;
        }
        if (contains_ci(cleaned, "\"Product\"") || contains_ci(cleaned, "\"Offer\"")) {
            meta.has_json_ld_product = true;
        }
    }
    if (!meta.json_ld_author.empty() &&
        (meta.author.empty() || meta.author_from_json_ld)) {
        meta.author = meta.json_ld_author;
        meta.author_from_json_ld = true;
    }
    if (!meta.json_ld_published_at.empty() &&
        (meta.published_at.empty() || meta.published_at_from_json_ld)) {
        meta.published_at = meta.json_ld_published_at;
        meta.published_at_from_json_ld = true;
    }
}

}

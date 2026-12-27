#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "sentinel/html/html_parser.hpp"
#include "sentinel/html/html_trace.hpp"

namespace sentinel::html {

enum class ExtractFormat : std::uint8_t {
    json = 0,
    markdown = 1,
};

struct ExtractedArticle {
    std::string title{};
    std::string author{};
    std::string published_at{};
    std::string language{"unknown"};
    std::string model{};
    std::vector<HtmlBlock> blocks{};
    std::vector<HtmlImage> images{};
    HtmlNavigation navigation{};
    TokenSavingsStats token_stats{};
    std::vector<HtmlTraceEntry> trace{};
    std::string annotated_html{};
    bool has_trace{false};
    bool has_snapshot{false};
    std::string clean_html{};
    std::string content_markdown{};
};

[[nodiscard]] bool parse_extract_format(std::string_view sv, ExtractFormat& out) noexcept;
[[nodiscard]] std::string_view extract_format_name(ExtractFormat fmt) noexcept;
[[nodiscard]] std::string render_article_markdown(const ExtractedArticle& article);
[[nodiscard]] std::string render_article_json(
    const ExtractedArticle& article,
    ExtractFormat requested_format = ExtractFormat::json);

}

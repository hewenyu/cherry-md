#pragma once

#include <string>
#include <string_view>

namespace sentinel::html {

struct HtmlMarkdownOptions {
    std::string title{};
    std::string author{};
    std::string published_at{};
    bool include_front_header{true};
};

[[nodiscard]] std::string convert_clean_html_to_markdown(
    std::string_view clean_html,
    std::string_view base_url = {},
    const HtmlMarkdownOptions& options = {});

}

#pragma once

#include <string>
#include <string_view>

namespace sentinel::html {

struct BylineExtraction {
    std::string author{};
    std::string published_at{};
    float confidence{0.0F};
};

[[nodiscard]] bool has_date_pattern(std::string_view text) noexcept;
[[nodiscard]] bool has_byline_cue(std::string_view text) noexcept;
[[nodiscard]] bool has_tail_boiler_cue(std::string_view text) noexcept;
[[nodiscard]] std::string normalize_date_string(std::string_view text);
[[nodiscard]] BylineExtraction extract_byline_spans(std::string_view text);

}

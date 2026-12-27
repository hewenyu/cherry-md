#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "sentinel/html/html_parser.hpp"

namespace sentinel::html {

struct BlockHashToken {
    std::uint64_t hash{0ULL};
    float weight{1.0F};
    bool is_class_token{false};
};

[[nodiscard]] std::uint32_t hash_tag_name_32(std::string_view tag) noexcept;
[[nodiscard]] float compute_title_overlap_ratio(
    std::string_view block_text,
    std::string_view doc_title) noexcept;
void compute_document_title_overlaps(
    std::vector<HtmlBlock>& blocks,
    std::string_view doc_title);

void emit_block_ngrams(
    const HtmlBlock& block,
    std::vector<BlockHashToken>& out,
    std::size_t max_text_tokens = 128U);

}

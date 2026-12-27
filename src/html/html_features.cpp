#include "sentinel/html/html_features.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sentinel::html {

namespace {

constexpr std::uint64_t kFnvOffset64 = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime64 = 1099511628211ULL;

std::uint64_t fnv1a_64_prefixed(std::string_view prefix, std::string_view body) noexcept {
    std::uint64_t h = kFnvOffset64;
    for (const unsigned char ch : prefix) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= kFnvPrime64;
    }
    for (const unsigned char ch : body) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= kFnvPrime64;
    }
    return h;
}

bool is_cjk_cp(std::uint32_t cp) noexcept {
    return (cp >= 0x4E00U && cp <= 0x9FFFU) ||
           (cp >= 0x3400U && cp <= 0x4DBFU) ||
           (cp >= 0x3040U && cp <= 0x30FFU) ||
           (cp >= 0xAC00U && cp <= 0xD7AFU);
}

std::uint32_t decode_utf8_cp(std::string_view text, std::size_t& i) noexcept {
    const auto b0 = static_cast<unsigned char>(text[i]);
    if ((b0 & 0x80U) == 0U) {
        ++i;
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0U && i + 1U < text.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU);
        i += 2U;
        return cp;
    }
    if ((b0 & 0xF0U) == 0xE0U && i + 2U < text.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 6U) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU);
        i += 3U;
        return cp;
    }
    if ((b0 & 0xF8U) == 0xF0U && i + 3U < text.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1U]) & 0x3FU)) << 12U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2U]) & 0x3FU)) << 6U) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 3U]) & 0x3FU);
        i += 4U;
        return cp;
    }
    ++i;
    return b0;
}

void collect_overlap_units(std::string_view text, std::vector<std::uint64_t>& units) {
    units.clear();
    std::string word;
    word.reserve(24U);
    auto flush_word = [&]() {
        if (word.size() >= 2U) {
            units.push_back(fnv1a_64_prefixed("w:", word));
        }
        word.clear();
    };
    std::size_t i = 0U;
    while (i < text.size()) {
        const std::size_t prev = i;
        const std::uint32_t cp = decode_utf8_cp(text, i);
        if (cp < 0x80U) {
            if (std::isalnum(static_cast<int>(cp)) != 0) {
                if (word.size() < 24U) {
                    word.push_back(static_cast<char>(std::tolower(static_cast<int>(cp))));
                }
            } else {
                flush_word();
            }
        } else {
            flush_word();
            if (is_cjk_cp(cp)) {
                units.push_back(fnv1a_64_prefixed("c:", text.substr(prev, i - prev)));
            }
        }
    }
    flush_word();
    std::sort(units.begin(), units.end());
    units.erase(std::unique(units.begin(), units.end()), units.end());
}

float overlap_against_sorted_title(
    const std::vector<std::uint64_t>& title_units,
    std::string_view block_text,
    std::vector<std::uint64_t>& scratch_block_units) noexcept {
    if (title_units.empty() || block_text.empty()) {
        return 0.0F;
    }
    collect_overlap_units(block_text, scratch_block_units);
    if (scratch_block_units.empty()) {
        return 0.0F;
    }
    std::size_t hits = 0U;
    std::size_t i = 0U;
    std::size_t j = 0U;
    while (i < title_units.size() && j < scratch_block_units.size()) {
        if (title_units[i] == scratch_block_units[j]) {
            ++hits;
            ++i;
            ++j;
        } else if (title_units[i] < scratch_block_units[j]) {
            ++i;
        } else {
            ++j;
        }
    }
    const std::size_t denom = std::min(title_units.size(), scratch_block_units.size());
    return (denom > 0U) ? static_cast<float>(hits) / static_cast<float>(denom) : 0.0F;
}

}

std::uint32_t hash_tag_name_32(std::string_view tag) noexcept {
    std::uint32_t h = 2166136261U;
    for (const unsigned char ch : tag) {
        h ^= static_cast<std::uint32_t>(std::tolower(ch));
        h *= 16777619U;
    }
    return h;
}

float compute_title_overlap_ratio(
    std::string_view block_text,
    std::string_view doc_title) noexcept {
    if (block_text.empty() || doc_title.empty()) {
        return 0.0F;
    }
    std::vector<std::uint64_t> title_units;
    std::vector<std::uint64_t> block_units;
    collect_overlap_units(doc_title, title_units);
    return overlap_against_sorted_title(title_units, block_text, block_units);
}

void compute_document_title_overlaps(
    std::vector<HtmlBlock>& blocks,
    std::string_view doc_title) {
    if (doc_title.empty() || blocks.empty()) {
        return;
    }
    std::vector<std::uint64_t> title_units;
    collect_overlap_units(doc_title, title_units);
    if (title_units.empty()) {
        return;
    }
    std::vector<std::uint64_t> scratch;
    scratch.reserve(64U);
    for (auto& blk : blocks) {
        if (blk.char_count <= 260U) {
            blk.title_overlap_ratio = overlap_against_sorted_title(title_units, blk.text, scratch);
        } else {
            blk.title_overlap_ratio = 0.0F;
        }
    }
}

void emit_block_ngrams(
    const HtmlBlock& block,
    std::vector<BlockHashToken>& out,
    std::size_t max_text_tokens) {
    std::size_t text_emitted = 0U;
    auto push_text = [&](std::uint64_t h, float w) {
        if (text_emitted < max_text_tokens) {
            out.push_back(BlockHashToken{h, w, false});
            ++text_emitted;
        }
    };

    std::string word;
    word.reserve(32U);
    auto flush_word = [&]() {
        if (word.size() >= 2U) {
            push_text(fnv1a_64_prefixed("w:", word), 1.0F);
            if (word.size() >= 5U) {
                push_text(fnv1a_64_prefixed("p3:", std::string_view(word).substr(0U, 3U)), 0.5F);
                push_text(fnv1a_64_prefixed("s3:", std::string_view(word).substr(word.size() - 3U, 3U)), 0.5F);
            }
        }
        word.clear();
    };

    std::string_view cjk_prev2{};
    std::string_view cjk_prev1{};
    std::size_t cjk_run_len = 0U;
    std::string gram;
    gram.reserve(12U);
    auto flush_cjk = [&]() {
        if (cjk_run_len == 1U) {
            push_text(fnv1a_64_prefixed("c1:", cjk_prev1), 0.6F);
        }
        cjk_prev2 = {};
        cjk_prev1 = {};
        cjk_run_len = 0U;
    };

    std::size_t i = 0U;
    while (i < block.text.size() && text_emitted < max_text_tokens) {
        const std::size_t prev = i;
        const std::uint32_t cp = decode_utf8_cp(block.text, i);
        if (cp < 0x80U) {
            flush_cjk();
            if (std::isalnum(static_cast<int>(cp)) != 0 || cp == '_' || cp == '-') {
                if (word.size() < 32U) {
                    word.push_back(static_cast<char>(std::tolower(static_cast<int>(cp))));
                }
            } else {
                flush_word();
            }
        } else if (is_cjk_cp(cp)) {
            flush_word();
            const std::string_view cur = std::string_view(block.text).substr(prev, i - prev);
            if (cjk_run_len == 0U) {
                cjk_prev1 = cur;
                cjk_run_len = 1U;
            } else if (cjk_run_len == 1U) {
                gram.clear();
                gram.append(cjk_prev1);
                gram.append(cur);
                push_text(fnv1a_64_prefixed("c2:", gram), 1.0F);
                cjk_prev2 = cjk_prev1;
                cjk_prev1 = cur;
                cjk_run_len = 2U;
            } else {
                gram.clear();
                gram.append(cjk_prev1);
                gram.append(cur);
                push_text(fnv1a_64_prefixed("c2:", gram), 1.0F);
                if (text_emitted < max_text_tokens) {
                    gram.clear();
                    gram.append(cjk_prev2);
                    gram.append(cjk_prev1);
                    gram.append(cur);
                    push_text(fnv1a_64_prefixed("c3:", gram), 0.75F);
                }
                cjk_prev2 = cjk_prev1;
                cjk_prev1 = cur;
                ++cjk_run_len;
            }
        } else {
            flush_word();
            flush_cjk();
        }
    }
    flush_word();
    flush_cjk();

    for (const auto& cls : block.class_tokens) {
        if (!cls.empty()) {
            out.push_back(BlockHashToken{fnv1a_64_prefixed("cls:", cls), 0.8F, true});
        }
    }
}

}

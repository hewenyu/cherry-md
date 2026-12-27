#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace sentinel::html {

struct ExtractedTableResult {
    bool is_layout_table{false};
    bool is_code_gutter_table{false};
    std::string code_language{};
    std::string content{};
    std::size_t end_pos{0U};
    std::size_t link_char_count{0U};
};

struct ExtractedPreResult {
    std::string code_text{};
    std::string code_language{};
    std::size_t end_pos{0U};
};

[[nodiscard]] std::string detect_code_language(
    std::string_view cls,
    std::string_view data_lang,
    std::string_view data_language);

[[nodiscard]] std::string format_inline_code_span(std::string_view code_text);

[[nodiscard]] std::string make_code_fence(
    std::string_view code_text,
    std::string_view language);

[[nodiscard]] ExtractedTableResult parse_table_subtree(
    std::string_view html,
    std::size_t after_open_gt,
    std::string_view table_cls,
    std::string_view table_id,
    std::string_view parent_cls = {},
    std::string_view table_role = {},
    bool preserve_edge_blank_lines = false);

[[nodiscard]] ExtractedPreResult parse_pre_subtree(
    std::string_view html,
    std::size_t after_open_gt,
    std::string_view pre_cls,
    std::string_view pre_data_lang,
    std::string_view pre_data_language,
    std::string_view parent_cls = {},
    bool preserve_edge_blank_lines = false);

}

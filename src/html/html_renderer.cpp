#include "sentinel/html/html_renderer.hpp"

#include <sstream>
#include <string>
#include <string_view>

#include "sentinel/html/html_table_code.hpp"
#include "sentinel/upstream/auth.hpp"
#include "sentinel/upstream/json.hpp"

namespace sentinel::html {

bool parse_extract_format(std::string_view sv, ExtractFormat& out) noexcept {
    const std::string lower = sentinel::to_lower_ascii(sentinel::trim_ascii(sv));
    if (lower == "json") {
        out = ExtractFormat::json;
        return true;
    }
    if (lower == "markdown" || lower == "md") {
        out = ExtractFormat::markdown;
        return true;
    }
    return false;
}

std::string_view extract_format_name(ExtractFormat fmt) noexcept {
    return (fmt == ExtractFormat::markdown) ? "markdown" : "json";
}

std::string render_article_markdown(const ExtractedArticle& article) {
    if (!article.content_markdown.empty()) {
        return article.content_markdown;
    }
    std::ostringstream oss;
    bool wrote_any = false;
    if (!article.title.empty()) {
        oss << "# " << article.title << "\n";
        wrote_any = true;
    }
    if (!article.author.empty() || !article.published_at.empty()) {
        if (wrote_any) {
            oss << "\n";
        }
        bool meta_started = false;
        if (!article.author.empty()) {
            oss << "Author: " << article.author;
            meta_started = true;
        }
        if (!article.published_at.empty()) {
            if (meta_started) {
                oss << " | ";
            }
            oss << "Published: " << article.published_at;
        }
        oss << "\n";
        wrote_any = true;
    }

    for (const auto& blk : article.blocks) {
        if (blk.text.empty()) {
            continue;
        }
        if (blk.tag == HtmlTagKind::h1 && blk.text == article.title) {
            continue;
        }
        if (wrote_any) {
            oss << "\n";
        }
        switch (blk.tag) {
            case HtmlTagKind::h1:
                oss << "# " << blk.text << "\n";
                break;
            case HtmlTagKind::h2:
                oss << "## " << blk.text << "\n";
                break;
            case HtmlTagKind::h3:
                oss << "### " << blk.text << "\n";
                break;
            case HtmlTagKind::h4:
                oss << "#### " << blk.text << "\n";
                break;
            case HtmlTagKind::h5:
                oss << "##### " << blk.text << "\n";
                break;
            case HtmlTagKind::h6:
                oss << "###### " << blk.text << "\n";
                break;
            case HtmlTagKind::li:
                oss << "- " << blk.text << "\n";
                break;
            case HtmlTagKind::blockquote:
                oss << "> " << blk.text << "\n";
                break;
            case HtmlTagKind::pre:
                oss << make_code_fence(blk.text, blk.code_language);
                break;
            case HtmlTagKind::table:
                oss << blk.text << "\n";
                break;
            default:
                oss << blk.text << "\n";
                break;
        }
        wrote_any = true;
    }
    return oss.str();
}

std::string render_article_json(
    const ExtractedArticle& article,
    ExtractFormat requested_format) {
    const std::string md = render_article_markdown(article);
    std::ostringstream oss;
    oss << "{\"title\":" << sentinel::json_escape_str(article.title)
        << ",\"author\":" << sentinel::json_escape_str(article.author)
        << ",\"published_at\":" << sentinel::json_escape_str(article.published_at)
        << ",\"language\":" << sentinel::json_escape_str(article.language)
        << ",\"model\":" << sentinel::json_escape_str(article.model)
        << ",\"format\":" << sentinel::json_escape_str(extract_format_name(requested_format))
        << ",\"content_markdown\":" << sentinel::json_escape_str(md)
        << ",\"token_stats\":{\"raw_html_bytes\":" << article.token_stats.raw_html_bytes
        << ",\"raw_estimated_tokens\":" << article.token_stats.raw_estimated_tokens
        << ",\"clean_markdown_bytes\":" << article.token_stats.clean_markdown_bytes
        << ",\"clean_estimated_tokens\":" << article.token_stats.clean_estimated_tokens
        << ",\"token_savings_ratio\":" << sentinel::format_fixed(article.token_stats.token_savings_ratio, 6)
        << "},\"navigation\":{\"prev_url\":" << sentinel::json_escape_str(article.navigation.prev_url)
        << ",\"next_url\":" << sentinel::json_escape_str(article.navigation.next_url)
        << ",\"toc_url\":" << sentinel::json_escape_str(article.navigation.toc_url)
        << "},\"images\":[";
    for (std::size_t i = 0U; i < article.images.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        const auto& img = article.images[i];
        oss << "{\"url\":" << sentinel::json_escape_str(img.resolved_url)
            << ",\"alt\":" << sentinel::json_escape_str(img.alt)
            << ",\"width\":" << img.width
            << ",\"height\":" << img.height
            << ",\"is_lazy_loaded\":" << (img.is_lazy_loaded ? "true" : "false")
            << ",\"dom_path\":" << sentinel::json_escape_str(img.dom_path) << "}";
    }
    oss << "],\"blocks\":[";
    for (std::size_t i = 0U; i < article.blocks.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        const auto& blk = article.blocks[i];
        oss << "{\"tag\":" << sentinel::json_escape_str(tag_kind_name(blk.tag))
            << ",\"depth\":" << blk.dom_depth
            << ",\"block_index\":" << blk.block_index
            << ",\"dom_path\":" << sentinel::json_escape_str(blk.dom_path)
            << ",\"raw_byte_offset\":" << blk.raw_byte_offset
            << ",\"raw_byte_end\":" << blk.raw_byte_end;
        if (!blk.code_language.empty()) {
            oss << ",\"code_language\":" << sentinel::json_escape_str(blk.code_language);
        }
        oss << ",\"text\":" << sentinel::json_escape_str(blk.text) << "}";
    }
    oss << "]";
    if (article.has_trace || !article.trace.empty()) {
        oss << ",\"trace\":[";
        for (std::size_t i = 0U; i < article.trace.size(); ++i) {
            if (i > 0U) {
                oss << ',';
            }
            const auto& tr = article.trace[i];
            oss << "{\"block_index\":" << tr.block_index
                << ",\"kept\":" << (tr.kept ? "true" : "false")
                << ",\"tag\":" << sentinel::json_escape_str(tag_kind_name(tr.tag))
                << ",\"dom_path\":" << sentinel::json_escape_str(tr.dom_path)
                << ",\"raw_byte_offset\":" << tr.raw_byte_offset
                << ",\"raw_byte_end\":" << tr.raw_byte_end
                << ",\"predicted_role\":" << sentinel::json_escape_str(tr.predicted_role)
                << ",\"confidence\":" << sentinel::format_fixed(static_cast<double>(tr.confidence), 6)
                << ",\"reason\":" << sentinel::json_escape_str(tr.reason)
                << ",\"preview_text\":" << sentinel::json_escape_str(tr.preview_text) << "}";
        }
        oss << "]";
    }
    if (article.has_snapshot || !article.annotated_html.empty()) {
        oss << ",\"annotated_html\":" << sentinel::json_escape_str(article.annotated_html);
    }
    if (!article.clean_html.empty()) {
        oss << ",\"clean_html\":" << sentinel::json_escape_str(article.clean_html);
    }
    oss << "}";
    return oss.str();
}

}

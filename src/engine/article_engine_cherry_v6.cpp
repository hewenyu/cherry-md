#include "sentinel/article/article_engine.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "sentinel/html/html_byline.hpp"
#include "sentinel/html/html_cherry_dom.hpp"
#include "sentinel/html/html_features.hpp"
#include "sentinel/html/html_markdown.hpp"
#include "sentinel/html/html_renderer.hpp"
#include "sentinel/html/html_trace.hpp"
#include "sentinel/micro_ml/runtime.hpp"

namespace sentinel::article {

namespace {

html::HtmlBlock item_to_html_block(const html::CherryCandidateItem& item) {
    html::HtmlBlock blk;
    blk.tag = item.tag;
    blk.dom_depth = item.dom_depth;
    blk.block_index = item.item_index;
    blk.sibling_index = item.sibling_index;
    blk.parent_tag_hash = item.parent_tag_hash;
    blk.parent_node_id = item.parent_node_id;
    blk.ancestor_node_ids = item.ancestor_node_ids;
    blk.parent_child_block_count = item.parent_child_item_count;
    blk.lca_jump_prev = item.lca_jump_prev;
    blk.lca_jump_next = item.lca_jump_next;
    blk.same_parent_prev = item.same_parent_prev;
    blk.same_parent_next = item.same_parent_next;
    blk.text = !item.plain_text.empty() ? item.plain_text : item.caption;
    blk.code_language = item.code_language;
    blk.raw_byte_offset = item.raw_byte_offset;
    blk.raw_byte_end = item.raw_byte_end;
    blk.dom_path = item.dom_path;
    blk.class_tokens = item.class_tokens;
    blk.byte_len = blk.text.size();
    blk.char_count = item.char_count;
    blk.cjk_char_count = item.cjk_char_count;
    blk.ascii_word_count = item.ascii_word_count;
    blk.digit_count = item.digit_count;
    blk.uppercase_count = item.uppercase_count;
    blk.newline_count = item.newline_count;
    blk.link_char_count = item.link_char_count;
    blk.punctuation_count = item.punctuation_count;
    blk.link_text_ratio = item.link_text_ratio;
    blk.title_overlap_ratio = item.title_overlap_ratio;
    blk.in_article_tag = item.in_article_tag;
    blk.in_main_tag = item.in_main_tag;
    blk.in_nav_or_aside = item.in_nav_or_aside;
    blk.in_header_or_footer = item.in_header_or_footer;
    blk.has_boiler_class = item.has_boiler_class;
    blk.has_content_class = item.has_content_class;
    blk.has_date_pattern = item.has_date_pattern;
    blk.has_byline_cue = item.has_byline_cue;
    blk.has_tail_boiler_cue = item.has_tail_boiler_cue;
    return blk;
}

float item_meta_title_overlap(const html::CherryDomDocument& doc, std::string_view text) {
    float ov = 0.0F;
    if (!doc.metadata.og_title.empty()) {
        ov = std::max(ov, html::compute_title_overlap_ratio(text, doc.metadata.og_title));
    }
    if (!doc.metadata.json_ld_headline.empty()) {
        ov = std::max(ov, html::compute_title_overlap_ratio(text, doc.metadata.json_ld_headline));
    }
    if (!doc.metadata.title.empty()) {
        ov = std::max(ov, html::compute_title_overlap_ratio(text, doc.metadata.title));
    }
    return ov;
}

}

Result<UnifiedV4ExtractOutput> ArticleEngine::extract_math_cherry_v6_impl(
    std::string_view html_input,
    std::string_view source_url,
    std::string_view model_name,
    ExtractOptions options) const {
    if (!math_cherry_v6_runner_.has_value()) {
        return Error{ErrorCode::backend_runtime_error, "math_cherry_v6 runner not initialized"};
    }

    const auto doc = html::parse_cherry_dom_tree(html_input, source_url);
    const auto built = build_math_cherry_v6_inputs(doc, kCherryV6MaxItems);
    auto pred_res = math_cherry_v6_runner_->predict(built.input);
    if (!pred_res) return pred_res.error();
    const auto& pred = pred_res.value();

    UnifiedV4ExtractOutput res;
    std::vector<float> cprobs(pred.coarse_logits.begin(), pred.coarse_logits.end());
    micro_ml::softmax_inplace(cprobs);
    res.route.coarse_probs = {
        static_cast<double>(cprobs[0]),
        static_cast<double>(cprobs[1]),
        static_cast<double>(cprobs[2]),
    };
    const std::uint32_t cc = std::min<std::uint32_t>(pred.coarse_class, 2U);
    static constexpr std::array<std::string_view, 3> kCoarseNames{
        "html_article", "html_ecommerce", "unknown",
    };
    static constexpr std::array<std::string_view, 3> kFineNames{
        "article_content", "ecommerce_page", "non_article",
    };
    res.route.target = std::string(kCoarseNames[cc]);
    res.route.fine_page_type = std::string(kFineNames[cc]);
    res.route.confidence = res.route.coarse_probs[cc];
    res.route.doc_worth_retaining = pred.doc_worth_retaining;
    res.route.doc_keep_prob = static_cast<double>(pred.doc_keep_prob);
    res.route.net_info_surplus = static_cast<double>(pred.net_info_surplus);

    auto& out = res.article;
    out.language = doc.detected_language;
    out.model = std::string(model_name);

    const std::size_t total_items = doc.items.size();
    const std::size_t n_scored = std::min(total_items, pred.kept_mask.size());
    std::vector<std::uint8_t> kept_mask(total_items, 0U);
    std::size_t first_kept = total_items;
    for (std::size_t i = 0U; i < n_scored; ++i) {
        kept_mask[i] = pred.kept_mask[i];
        if (kept_mask[i] != 0U && first_kept == total_items) first_kept = i;
    }

    std::size_t skip_title_idx = static_cast<std::size_t>(-1);
    const bool has_meta_title =
        !doc.metadata.og_title.empty() || !doc.metadata.json_ld_headline.empty() || !doc.metadata.title.empty();
    const std::size_t title_scan_lim = std::min<std::size_t>(
        total_items, (first_kept < total_items) ? std::max<std::size_t>(first_kept + 4U, 40U) : 60U);
    float best_h1_score = -1.0F;
    std::size_t best_h1_idx = total_items;
    for (std::size_t i = 0U; i < title_scan_lim; ++i) {
        const auto& item = doc.items[i];
        if (item.kind != html::CherryItemKind::heading || item.heading_level != 1U) continue;
        if (item.in_nav_or_aside || item.in_header_or_footer || item.char_count == 0U || item.char_count > 260U) {
            continue;
        }
        const float ov = has_meta_title ? item_meta_title_overlap(doc, item.plain_text) : 0.5F;
        float sc = ov * 1.6F + (item.in_article_tag || item.in_main_tag ? 0.20F : 0.0F) +
                   (i < 16U ? 0.12F : 0.0F) - (item.has_boiler_class ? 0.50F : 0.0F);
        if (sc > best_h1_score) {
            best_h1_score = sc;
            best_h1_idx = i;
        }
    }
    if (best_h1_idx < total_items && (!has_meta_title || best_h1_score >= 0.45F)) {
        skip_title_idx = best_h1_idx;
        out.title = doc.items[best_h1_idx].plain_text;
    } else if (!doc.metadata.og_title.empty()) {
        out.title = doc.metadata.og_title;
    } else if (!doc.metadata.json_ld_headline.empty()) {
        out.title = doc.metadata.json_ld_headline;
    } else if (!doc.metadata.title.empty()) {
        out.title = doc.metadata.title;
    } else if (best_h1_idx < total_items) {
        skip_title_idx = best_h1_idx;
        out.title = doc.items[best_h1_idx].plain_text;
    }

    out.author = !doc.metadata.author.empty() ? doc.metadata.author : doc.metadata.json_ld_author;
    out.published_at = !doc.metadata.published_at.empty()
        ? doc.metadata.published_at
        : doc.metadata.json_ld_published_at;
    if (doc.metadata.json_ld_author_from_article && !doc.metadata.json_ld_author.empty() &&
        (out.author.empty() || doc.metadata.author_from_json_ld)) {
        out.author = doc.metadata.json_ld_author;
    }
    if (doc.metadata.json_ld_published_at_from_article && !doc.metadata.json_ld_published_at.empty() &&
        (out.published_at.empty() || doc.metadata.published_at_from_json_ld)) {
        out.published_at = doc.metadata.json_ld_published_at;
    }

    if (out.author.empty() || out.published_at.empty()) {
        const std::size_t byline_lim = std::min<std::size_t>(
            total_items, (first_kept < total_items) ? std::max<std::size_t>(first_kept + 4U, 36U) : 40U);
        float best_auth_conf = 0.0F;
        float best_date_conf = 0.0F;
        for (std::size_t i = 0U; i < byline_lim; ++i) {
            if (i == skip_title_idx) continue;
            const auto& item = doc.items[i];
            if (item.char_count == 0U || item.char_count > 280U ||
                item.in_nav_or_aside || item.has_tail_boiler_cue) {
                continue;
            }
            if (!item.has_byline_cue && !item.has_date_pattern && kept_mask[i] != 0U) continue;
            const auto by = html::extract_byline_spans(item.plain_text);
            const float prox = (skip_title_idx < total_items &&
                                ((i > skip_title_idx ? i - skip_title_idx : skip_title_idx - i) <= 4U))
                ? 0.20F : 0.0F;
            if (!by.author.empty() && (out.author.empty() || by.confidence + prox > best_auth_conf)) {
                if (best_auth_conf == 0.0F || out.author.empty() || by.confidence + prox > best_auth_conf) {
                    if (out.author.empty() || best_auth_conf > 0.0F) {
                        best_auth_conf = by.confidence + prox;
                        out.author = by.author;
                    }
                }
            }
            if (!by.published_at.empty() && (out.published_at.empty() || best_date_conf > 0.0F)) {
                if (by.confidence + prox > best_date_conf) {
                    best_date_conf = by.confidence + prox;
                    out.published_at = by.published_at;
                }
            } else if (out.published_at.empty() && item.has_date_pattern) {
                const std::string nd = html::normalize_date_string(item.plain_text);
                if (!nd.empty()) {
                    best_date_conf = 0.45F + prox;
                    out.published_at = nd;
                }
            }
        }
    }

    out.navigation = html::extract_validated_navigation(doc);
    out.clean_html = html::extract_cherry_main_html(doc, kept_mask, skip_title_idx);
    html::HtmlMarkdownOptions md_opts;
    md_opts.title = out.title;
    md_opts.author = out.author;
    md_opts.published_at = out.published_at;
    md_opts.include_front_header = true;
    out.content_markdown = html::convert_clean_html_to_markdown(out.clean_html, doc.effective_base_url, md_opts);

    std::unordered_set<std::string> seen_imgs;
    for (std::size_t i = 0U; i < total_items; ++i) {
        if (kept_mask[i] == 0U || i == skip_title_idx) continue;
        const auto& item = doc.items[i];
        out.blocks.push_back(item_to_html_block(item));
        for (const auto& img : item.images) {
            if (!img.resolved_url.empty() && !img.is_tracker_or_placeholder && !img.has_ad_hint &&
                seen_imgs.insert(img.resolved_url).second) {
                out.images.push_back(img);
            }
        }
    }

    out.token_stats = html::compute_token_savings(html_input, out.content_markdown);

    const bool need_trace = options.include_trace || options.include_snapshot;
    std::vector<html::HtmlTraceEntry> trace_entries;
    if (need_trace) {
        trace_entries.reserve(total_items);
        for (std::size_t i = 0U; i < total_items; ++i) {
            const auto& item = doc.items[i];
            html::HtmlTraceEntry tr;
            tr.block_index = item.item_index;
            tr.kept = (kept_mask[i] != 0U) || (i == skip_title_idx);
            tr.tag = item.tag;
            tr.dom_path = item.dom_path;
            tr.raw_byte_offset = item.raw_byte_offset;
            tr.raw_byte_end = item.raw_byte_end;
            const std::string_view prev_src = !item.plain_text.empty()
                ? std::string_view(item.plain_text)
                : (!item.caption.empty()
                       ? std::string_view(item.caption)
                       : (!item.images.empty() ? std::string_view(item.images[0].resolved_url) : std::string_view{}));
            tr.preview_text = html::utf8_safe_preview(prev_src, 140U);
            if (i < n_scored) {
                if (i == skip_title_idx) {
                    tr.predicted_role = "title";
                    tr.confidence = 1.0F;
                    tr.reason = "v6_math_cherry_title";
                } else if (kept_mask[i] != 0U) {
                    tr.predicted_role = "body";
                    tr.confidence = (i < pred.keep_marginals.size()) ? pred.keep_marginals[i] : 1.0F;
                    tr.reason = (item.kind == html::CherryItemKind::figure_or_image ||
                                 item.kind == html::CherryItemKind::demo_block)
                        ? "v6_math_cherry_media_body"
                        : "v6_math_cherry_body";
                } else {
                    tr.predicted_role = "noise";
                    tr.confidence = (i < pred.keep_marginals.size()) ? (1.0F - pred.keep_marginals[i]) : 1.0F;
                    tr.reason = "v6_math_cherry_noise";
                }
            } else {
                tr.predicted_role = "truncated";
                tr.confidence = 0.0F;
                tr.reason = "exceeded_v6_max_items";
            }
            trace_entries.push_back(std::move(tr));
        }
    }

    if (options.include_snapshot) {
        out.has_snapshot = true;
        out.annotated_html = html::render_annotated_html_snapshot(
            html_input, doc.effective_base_url, trace_entries);
    }
    if (options.include_trace) {
        out.has_trace = true;
        out.trace = std::move(trace_entries);
    }
    return res;
}

}

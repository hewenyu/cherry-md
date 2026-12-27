#include "sentinel/article/article_engine.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include "sentinel/html/html_renderer.hpp"
#include "sentinel/micro_ml/embedded_weights.hpp"
#include "sentinel/upstream/json.hpp"

namespace sentinel::article {

Result<ArticleEngine> ArticleEngine::create_default() {
    const auto bytes = micro_ml::embedded_math_cherry_v6_sxm();
    const std::span<const std::byte> raw_span(
        reinterpret_cast<const std::byte*>(bytes.data()),
        bytes.size());
    auto model_res = micro_ml::deserialize_sxm(raw_span);
    if (!model_res) {
        return model_res.error();
    }
    return create_from_model(std::move(model_res).value());
}

Result<ArticleEngine> ArticleEngine::create_from_model(micro_ml::SxmModel model) {
    if (model.kind != micro_ml::SxmModelKind::math_cherry_v6) {
        return Error{ErrorCode::schema_mismatch, "expected math_cherry_v6 SXM model"};
    }
    auto runner_res = micro_ml::MathCherryV6Runner::create(std::move(model));
    if (!runner_res) {
        return runner_res.error();
    }
    return ArticleEngine(std::move(runner_res).value());
}

#if !defined(__wasm__)
Result<ArticleEngine> ArticleEngine::create_from_file(const std::filesystem::path& path) {
    auto model_res = micro_ml::load_sxm_file(path);
    if (!model_res) {
        return model_res.error();
    }
    return create_from_model(std::move(model_res).value());
}
#endif

Result<UnifiedV4ExtractOutput> ArticleEngine::extract_unified(
    std::string_view html_input,
    std::string_view source_url,
    std::string_view model_name,
    ExtractOptions options) const {
    return extract_math_cherry_v6_impl(html_input, source_url, model_name, options);
}

std::string format_unified_analyze_json(
    const UnifiedV4ExtractOutput& out,
    std::string_view final_url,
    std::size_t raw_probe_bytes,
    double engine_latency_ms,
    std::string_view weight_source,
    std::uint64_t weight_bytes) {
    const auto& rt = out.route;
    const auto& art = out.article;
    const std::string md = html::render_article_markdown(art);

    std::ostringstream oss;
    oss << "{\"title\":" << sentinel::json_escape_str(art.title)
        << ",\"author\":" << sentinel::json_escape_str(art.author)
        << ",\"published_at\":" << sentinel::json_escape_str(art.published_at)
        << ",\"language\":" << sentinel::json_escape_str(art.language)
        << ",\"final_url\":" << sentinel::json_escape_str(final_url)
        << ",\"route\":{\"target\":" << sentinel::json_escape_str(rt.target)
        << ",\"confidence\":" << sentinel::format_fixed(rt.confidence, 6)
        << ",\"probe_bytes\":" << raw_probe_bytes
        << ",\"class_probs\":{\"html_article\":" << sentinel::format_fixed(rt.coarse_probs[0], 6)
        << ",\"html_ecommerce\":" << sentinel::format_fixed(rt.coarse_probs[1], 6)
        << ",\"unknown\":" << sentinel::format_fixed(rt.coarse_probs[2], 6)
        << "},\"model\":\"cherry-md-v6\"}"
        << ",\"document_decision\":{\"fine_page_type\":" << sentinel::json_escape_str(rt.fine_page_type)
        << ",\"worth_retaining\":" << (rt.doc_worth_retaining ? "true" : "false")
        << ",\"keep_prob\":" << sentinel::format_fixed(rt.doc_keep_prob, 6)
        << ",\"net_info_surplus\":" << sentinel::format_fixed(rt.net_info_surplus, 6) << "}"
        << ",\"engine_latency_ms\":" << sentinel::format_fixed(engine_latency_ms, 3)
        << ",\"article\":{\"weight_source\":" << sentinel::json_escape_str(weight_source)
        << ",\"weight_bytes\":" << weight_bytes << "}"
        << ",\"model_weight_bytes\":{\"router\":0"
        << ",\"article\":" << weight_bytes
        << ",\"router_source\":\"unified-in-v6\""
        << ",\"article_source\":" << sentinel::json_escape_str(weight_source) << "}"
        << ",\"token_stats\":{\"raw_html_bytes\":" << art.token_stats.raw_html_bytes
        << ",\"raw_estimated_tokens\":" << art.token_stats.raw_estimated_tokens
        << ",\"clean_markdown_bytes\":" << art.token_stats.clean_markdown_bytes
        << ",\"clean_estimated_tokens\":" << art.token_stats.clean_estimated_tokens
        << ",\"token_savings_ratio\":" << sentinel::format_fixed(art.token_stats.token_savings_ratio, 6)
        << "},\"content_markdown\":" << sentinel::json_escape_str(md)
        << ",\"clean_html\":" << sentinel::json_escape_str(art.clean_html)
        << ",\"navigation\":{\"prev_url\":" << sentinel::json_escape_str(art.navigation.prev_url)
        << ",\"next_url\":" << sentinel::json_escape_str(art.navigation.next_url)
        << ",\"toc_url\":" << sentinel::json_escape_str(art.navigation.toc_url)
        << "},\"images\":[";

    for (std::size_t i = 0U; i < art.images.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        const auto& img = art.images[i];
        oss << "{\"url\":" << sentinel::json_escape_str(img.resolved_url)
            << ",\"alt\":" << sentinel::json_escape_str(img.alt)
            << ",\"width\":" << img.width
            << ",\"height\":" << img.height
            << ",\"is_lazy_loaded\":" << (img.is_lazy_loaded ? "true" : "false")
            << ",\"dom_path\":" << sentinel::json_escape_str(img.dom_path) << "}";
    }

    oss << "],\"blocks\":[";
    for (std::size_t i = 0U; i < art.blocks.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        const auto& blk = art.blocks[i];
        oss << "{\"tag\":" << sentinel::json_escape_str(html::tag_kind_name(blk.tag))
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

    oss << "],\"trace\":[";
    for (std::size_t i = 0U; i < art.trace.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        const auto& tr = art.trace[i];
        oss << "{\"block_index\":" << tr.block_index
            << ",\"kept\":" << (tr.kept ? "true" : "false")
            << ",\"tag\":" << sentinel::json_escape_str(html::tag_kind_name(tr.tag))
            << ",\"dom_path\":" << sentinel::json_escape_str(tr.dom_path)
            << ",\"raw_byte_offset\":" << tr.raw_byte_offset
            << ",\"raw_byte_end\":" << tr.raw_byte_end
            << ",\"predicted_role\":" << sentinel::json_escape_str(tr.predicted_role)
            << ",\"confidence\":" << sentinel::format_fixed(static_cast<double>(tr.confidence), 6)
            << ",\"reason\":" << sentinel::json_escape_str(tr.reason)
            << ",\"preview_text\":" << sentinel::json_escape_str(tr.preview_text) << "}";
    }

    oss << "],\"annotated_html\":" << sentinel::json_escape_str(art.annotated_html) << "}";
    return oss.str();
}

}

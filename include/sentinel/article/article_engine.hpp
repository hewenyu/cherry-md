#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#if !defined(__wasm__)
#include <filesystem>
#endif
#include <optional>
#include <string>
#include <string_view>

#include "sentinel/article/article_cherry_v6_features.hpp"
#include "sentinel/html/html_parser.hpp"
#include "sentinel/html/html_renderer.hpp"
#include "sentinel/micro_ml/math_cherry_v6.hpp"
#include "sentinel/micro_ml/sxm_format.hpp"
#include "sentinel/upstream/error.hpp"

namespace sentinel::article {

inline constexpr std::size_t kV4NumDocClasses = 8U;

struct ExtractOptions {
    bool include_trace{false};
    bool include_snapshot{false};
};

struct UnifiedV4RouteSummary {
    std::string target{"unknown"};
    std::string fine_page_type{"non_article"};
    double confidence{0.0};
    std::array<double, 3> coarse_probs{0.0, 0.0, 1.0};
    std::array<double, kV4NumDocClasses> fine_probs{};
    bool doc_worth_retaining{false};
    double doc_keep_prob{0.0};
    double net_info_surplus{0.0};
};

struct UnifiedV4ExtractOutput {
    UnifiedV4RouteSummary route{};
    html::ExtractedArticle article{};
};

class ArticleEngine {
public:
    [[nodiscard]] static Result<ArticleEngine> create_default();
    [[nodiscard]] static Result<ArticleEngine> create_from_model(micro_ml::SxmModel model);
#if !defined(__wasm__)
    [[nodiscard]] static Result<ArticleEngine> create_from_file(const std::filesystem::path& path);
#endif

    [[nodiscard]] bool is_math_cherry_v6() const noexcept { return math_cherry_v6_runner_.has_value(); }

    [[nodiscard]] Result<UnifiedV4ExtractOutput> extract_unified(
        std::string_view html_input,
        std::string_view source_url = {},
        std::string_view model_name = "cherry-md-v6",
        ExtractOptions options = {}) const;

private:
    explicit ArticleEngine(micro_ml::MathCherryV6Runner runner)
        : math_cherry_v6_runner_(std::move(runner)) {}

    [[nodiscard]] Result<UnifiedV4ExtractOutput> extract_math_cherry_v6_impl(
        std::string_view html_input,
        std::string_view source_url,
        std::string_view model_name,
        ExtractOptions options) const;

    std::optional<micro_ml::MathCherryV6Runner> math_cherry_v6_runner_{};
};

[[nodiscard]] std::string format_unified_analyze_json(
    const UnifiedV4ExtractOutput& out,
    std::string_view final_url,
    std::size_t raw_probe_bytes,
    double engine_latency_ms = 0.0,
    std::string_view weight_source = "math_cherry_v6.sxm · WASM INT8",
    std::uint64_t weight_bytes = 23227ULL);

}

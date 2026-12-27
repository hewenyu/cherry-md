#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "sentinel/article/article_engine.hpp"
#include "sentinel/micro_ml/embedded_weights.hpp"
#include "sentinel/upstream/json.hpp"

namespace {

std::optional<sentinel::article::ArticleEngine> g_engine{};
std::string g_output{};

bool ensure_engine() {
    if (g_engine.has_value()) {
        return true;
    }
    auto res = sentinel::article::ArticleEngine::create_default();
    if (!res) {
        g_output = "{\"error\":" + sentinel::json_escape_str(res.error().message) + "}";
        return false;
    }
    g_engine.emplace(std::move(res).value());
    return true;
}

}

extern "C" {

__attribute__((visibility("default")))
std::uint8_t* cherry_alloc(std::uint32_t size) {
    return static_cast<std::uint8_t*>(std::malloc(size > 0U ? static_cast<std::size_t>(size) : 1U));
}

__attribute__((visibility("default")))
void cherry_free(void* ptr) {
    std::free(ptr);
}

__attribute__((visibility("default")))
int cherry_init() {
    return ensure_engine() ? 1 : 0;
}

__attribute__((visibility("default")))
std::uint32_t cherry_weight_bytes() {
    return static_cast<std::uint32_t>(sentinel::micro_ml::embedded_math_cherry_v6_sxm().size());
}

__attribute__((visibility("default")))
int cherry_analyze(
    const char* html_ptr,
    std::uint32_t html_len,
    const char* url_ptr,
    std::uint32_t url_len,
    int include_snapshot) {
    if (!ensure_engine()) {
        return 0;
    }
    const std::string_view html_sv(html_ptr != nullptr ? html_ptr : "", static_cast<std::size_t>(html_len));
    const std::string_view url_sv(url_ptr != nullptr ? url_ptr : "", static_cast<std::size_t>(url_len));
    auto res = g_engine->extract_unified(
        html_sv,
        url_sv,
        "cherry-md-v6",
        sentinel::article::ExtractOptions{true, include_snapshot != 0});
    if (!res) {
        g_output = "{\"error\":" + sentinel::json_escape_str(res.error().message) + "}";
        return 0;
    }
    const auto weight_bytes = static_cast<std::uint64_t>(
        sentinel::micro_ml::embedded_math_cherry_v6_sxm().size());
    g_output = sentinel::article::format_unified_analyze_json(
        res.value(),
        url_sv,
        html_sv.size(),
        0.0,
        "math_cherry_v6.sxm · WASM INT8",
        weight_bytes);
    return 1;
}

__attribute__((visibility("default")))
const char* cherry_output_ptr() {
    return g_output.data();
}

__attribute__((visibility("default")))
std::uint32_t cherry_output_len() {
    return static_cast<std::uint32_t>(g_output.size());
}

__attribute__((visibility("default")))
void cherry_clear_output() {
    g_output.clear();
    g_output.shrink_to_fit();
}

}

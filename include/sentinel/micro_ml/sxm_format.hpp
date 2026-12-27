#pragma once

#include <cstddef>
#include <cstdint>
#if !defined(__wasm__)
#include <filesystem>
#endif
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "sentinel/upstream/error.hpp"

namespace sentinel::micro_ml {

inline constexpr std::string_view kSxmMagic = "SXM1";
inline constexpr std::uint32_t kSxmFormatVersion = 1U;

enum class SxmModelKind : std::uint32_t {
    linear_classifier = 1U,
    mlp_classifier = 2U,
    block_scorer = 3U,
    sequence_tcn_crf = 4U,
    unified_html_v4 = 5U,
    math_tree_rd_v5 = 6U,
    math_cherry_v6 = 7U,
};

enum class SxmTensorDType : std::uint8_t {
    fp32 = 1U,
    int8_per_row = 2U,
};

struct SxmTensor {
    std::string name{};
    SxmTensorDType dtype{SxmTensorDType::fp32};
    std::uint32_t rows{0U};
    std::uint32_t cols{0U};
    std::vector<float> fp32_data{};
    std::vector<std::int8_t> int8_data{};
    std::vector<float> row_scales{};
};

struct SxmModel {
    SxmModelKind kind{SxmModelKind::linear_classifier};
    std::uint64_t schema_hash{0ULL};
    std::uint32_t num_features{0U};
    std::uint32_t num_classes{0U};
    std::uint32_t hidden_dim{0U};
    std::vector<std::string> class_names{};
    std::vector<SxmTensor> tensors{};

    [[nodiscard]] const SxmTensor* find_tensor(std::string_view name) const noexcept;
};

[[nodiscard]] SxmTensor quantize_fp32_to_int8_per_row(const SxmTensor& src);
[[nodiscard]] Result<std::vector<std::byte>> serialize_sxm(const SxmModel& model);
[[nodiscard]] Result<SxmModel> deserialize_sxm(std::span<const std::byte> data);
#if !defined(__wasm__)
[[nodiscard]] Result<std::monostate> save_sxm_file(
    const std::filesystem::path& path,
    const SxmModel& model);
[[nodiscard]] Result<SxmModel> load_sxm_file(const std::filesystem::path& path);
#endif

}

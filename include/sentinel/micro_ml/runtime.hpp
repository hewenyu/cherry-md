#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "sentinel/micro_ml/sxm_format.hpp"
#include "sentinel/upstream/error.hpp"

namespace sentinel::micro_ml {

[[nodiscard]] std::uint64_t fnv1a_64(std::string_view text) noexcept;

void hash_feature_add(
    std::span<float> dst,
    std::string_view key,
    float value = 1.0F,
    std::size_t start_col = 0U,
    std::size_t num_buckets = 0U) noexcept;

void hash_text_ngrams(
    std::span<float> dst,
    std::string_view text,
    std::size_t start_col,
    std::size_t num_buckets,
    float weight = 1.0F) noexcept;

void linear_forward_fp32(
    std::span<const float> input,
    std::span<const float> weights,
    std::span<const float> bias,
    std::uint32_t out_dim,
    std::uint32_t in_dim,
    std::span<float> output) noexcept;

void linear_forward_int8(
    std::span<const float> input,
    std::span<const std::int8_t> weights_q,
    std::span<const float> row_scales,
    std::span<const float> bias,
    std::uint32_t out_dim,
    std::uint32_t in_dim,
    std::span<float> output) noexcept;

[[nodiscard]] Result<std::monostate> linear_forward(
    std::span<const float> input,
    const SxmTensor& weight,
    const SxmTensor* bias,
    std::span<float> output);

void relu_inplace(std::span<float> values) noexcept;
[[nodiscard]] float sigmoid(float x) noexcept;
void softmax_inplace(std::span<float> logits) noexcept;

class MicroModelRunner {
public:
    [[nodiscard]] static Result<MicroModelRunner> create(SxmModel model);

    [[nodiscard]] const SxmModel& model() const noexcept { return model_; }
    [[nodiscard]] Result<std::vector<float>> predict_logits(std::span<const float> features) const;
    [[nodiscard]] Result<std::vector<float>> predict_probabilities(
        std::span<const float> features) const;
    [[nodiscard]] Result<float> predict_binary_probability(std::span<const float> features) const;

private:
    explicit MicroModelRunner(SxmModel model) : model_(std::move(model)) {}

    SxmModel model_{};
};

}

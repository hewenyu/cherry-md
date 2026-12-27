#include "sentinel/micro_ml/runtime.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace sentinel::micro_ml {

std::uint64_t fnv1a_64(std::string_view text) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (const unsigned char ch : text) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= 1099511628211ULL;
    }
    return h;
}

void hash_feature_add(
    std::span<float> dst,
    std::string_view key,
    float value,
    std::size_t start_col,
    std::size_t num_buckets) noexcept {
    if (start_col >= dst.size()) {
        return;
    }
    const std::size_t avail = dst.size() - start_col;
    const std::size_t buckets = (num_buckets == 0U || num_buckets > avail) ? avail : num_buckets;
    if (buckets == 0U) {
        return;
    }
    const std::uint64_t h = fnv1a_64(key);
    const std::size_t idx = start_col + static_cast<std::size_t>(h % buckets);
    const float sign = ((h >> 63U) == 0ULL) ? 1.0F : -1.0F;
    dst[idx] += sign * value;
}

void hash_text_ngrams(
    std::span<float> dst,
    std::string_view text,
    std::size_t start_col,
    std::size_t num_buckets,
    float weight) noexcept {
    if (text.empty() || num_buckets == 0U || start_col >= dst.size()) {
        return;
    }
    std::string token;
    token.reserve(32U);
    auto flush = [&]() {
        if (token.size() >= 2U) {
            hash_feature_add(dst, token, weight, start_col, num_buckets);
        }
        token.clear();
    };
    for (std::size_t i = 0U; i < text.size(); ++i) {
        const auto ch = static_cast<unsigned char>(text[i]);
        if (ch < 0x80U) {
            if (std::isalnum(ch) || ch == '_' || ch == '-') {
                if (token.size() < 32U) {
                    token.push_back(static_cast<char>(std::tolower(ch)));
                }
            } else {
                flush();
            }
        } else {
            flush();
            if ((ch & 0xF0U) == 0xE0U && i + 2U < text.size()) {
                hash_feature_add(dst, text.substr(i, 3U), weight, start_col, num_buckets);
                i += 2U;
            }
        }
    }
    flush();
}

void linear_forward_fp32(
    std::span<const float> input,
    std::span<const float> weights,
    std::span<const float> bias,
    std::uint32_t out_dim,
    std::uint32_t in_dim,
    std::span<float> output) noexcept {
    for (std::uint32_t r = 0U; r < out_dim; ++r) {
        float acc = (r < bias.size()) ? bias[r] : 0.0F;
        const std::size_t off = static_cast<std::size_t>(r) * static_cast<std::size_t>(in_dim);
        for (std::uint32_t c = 0U; c < in_dim; ++c) {
            acc += weights[off + c] * input[c];
        }
        output[r] = acc;
    }
}

void linear_forward_int8(
    std::span<const float> input,
    std::span<const std::int8_t> weights_q,
    std::span<const float> row_scales,
    std::span<const float> bias,
    std::uint32_t out_dim,
    std::uint32_t in_dim,
    std::span<float> output) noexcept {
    for (std::uint32_t r = 0U; r < out_dim; ++r) {
        float acc = 0.0F;
        const std::size_t off = static_cast<std::size_t>(r) * static_cast<std::size_t>(in_dim);
        for (std::uint32_t c = 0U; c < in_dim; ++c) {
            acc += static_cast<float>(weights_q[off + c]) * input[c];
        }
        const float b = (r < bias.size()) ? bias[r] : 0.0F;
        output[r] = acc * row_scales[r] + b;
    }
}

Result<std::monostate> linear_forward(
    std::span<const float> input,
    const SxmTensor& weight,
    const SxmTensor* bias,
    std::span<float> output) {
    if (input.size() != weight.cols || output.size() != weight.rows) {
        return Error{ErrorCode::invalid_argument, "linear_forward dimension mismatch"};
    }
    const std::uint64_t elems =
        static_cast<std::uint64_t>(weight.rows) * static_cast<std::uint64_t>(weight.cols);
    std::span<const float> bias_span{};
    if (bias != nullptr) {
        if (bias->dtype != SxmTensorDType::fp32 || bias->fp32_data.size() != weight.rows) {
            return Error{ErrorCode::schema_mismatch, "linear_forward bias mismatch"};
        }
        bias_span = bias->fp32_data;
    }
    if (weight.dtype == SxmTensorDType::fp32) {
        if (weight.fp32_data.size() != elems) {
            return Error{ErrorCode::schema_mismatch, "linear_forward FP32 weight size mismatch"};
        }
        linear_forward_fp32(input, weight.fp32_data, bias_span, weight.rows, weight.cols, output);
        return std::monostate{};
    }
    if (weight.dtype == SxmTensorDType::int8_per_row) {
        if (weight.int8_data.size() != elems || weight.row_scales.size() != weight.rows) {
            return Error{ErrorCode::schema_mismatch, "linear_forward INT8 weight size mismatch"};
        }
        for (const float sc : weight.row_scales) {
            if (!std::isfinite(sc) || sc <= 0.0F) {
                return Error{ErrorCode::schema_mismatch, "linear_forward INT8 weight has invalid scale"};
            }
        }
        linear_forward_int8(
            input,
            weight.int8_data,
            weight.row_scales,
            bias_span,
            weight.rows,
            weight.cols,
            output);
        return std::monostate{};
    }
    return Error{ErrorCode::unsupported, "unsupported weight dtype"};
}

void relu_inplace(std::span<float> values) noexcept {
    for (float& v : values) {
        if (v < 0.0F) {
            v = 0.0F;
        }
    }
}

float sigmoid(float x) noexcept {
    if (x >= 0.0F) {
        const float z = std::exp(-x);
        return 1.0F / (1.0F + z);
    }
    const float z = std::exp(x);
    return z / (1.0F + z);
}

void softmax_inplace(std::span<float> logits) noexcept {
    if (logits.empty()) {
        return;
    }
    float max_v = logits[0];
    for (const float v : logits) {
        max_v = std::max(max_v, v);
    }
    float sum = 0.0F;
    for (float& v : logits) {
        v = std::exp(v - max_v);
        sum += v;
    }
    if (sum > 0.0F) {
        const float inv = 1.0F / sum;
        for (float& v : logits) {
            v *= inv;
        }
    }
}

namespace {

Result<std::monostate> validate_weight_tensor(
    const SxmTensor* t,
    std::string_view name,
    std::uint32_t expected_rows,
    std::uint32_t expected_cols) {
    if (t == nullptr) {
        return Error{ErrorCode::schema_mismatch, "SXM model missing required weight tensor '" + std::string(name) + "'"};
    }
    if (t->rows != expected_rows || t->cols != expected_cols) {
        return Error{ErrorCode::schema_mismatch, "SXM weight tensor '" + std::string(name) + "' shape mismatch"};
    }
    const std::uint64_t elems =
        static_cast<std::uint64_t>(t->rows) * static_cast<std::uint64_t>(t->cols);
    if (elems == 0ULL) {
        return Error{ErrorCode::schema_mismatch, "SXM weight tensor '" + std::string(name) + "' is empty"};
    }
    if (t->dtype == SxmTensorDType::fp32) {
        if (t->fp32_data.size() != elems) {
            return Error{ErrorCode::schema_mismatch, "SXM FP32 tensor '" + std::string(name) + "' buffer size mismatch"};
        }
        for (const float v : t->fp32_data) {
            if (!std::isfinite(v)) {
                return Error{ErrorCode::schema_mismatch, "SXM FP32 tensor '" + std::string(name) + "' contains non-finite value"};
            }
        }
        return std::monostate{};
    }
    if (t->dtype == SxmTensorDType::int8_per_row) {
        if (t->int8_data.size() != elems || t->row_scales.size() != t->rows) {
            return Error{ErrorCode::schema_mismatch, "SXM INT8 tensor '" + std::string(name) + "' buffer or scales size mismatch"};
        }
        for (const float sc : t->row_scales) {
            if (!std::isfinite(sc) || sc <= 0.0F) {
                return Error{ErrorCode::schema_mismatch, "SXM INT8 tensor '" + std::string(name) + "' has invalid scale"};
            }
        }
        return std::monostate{};
    }
    return Error{ErrorCode::unsupported, "SXM weight tensor '" + std::string(name) + "' has unsupported dtype"};
}

Result<std::monostate> validate_bias_tensor(
    const SxmTensor* t,
    std::string_view name,
    std::uint32_t expected_dim) {
    if (t == nullptr) {
        return Error{ErrorCode::schema_mismatch, "SXM model missing required bias tensor '" + std::string(name) + "'"};
    }
    if (t->dtype != SxmTensorDType::fp32) {
        return Error{ErrorCode::schema_mismatch, "SXM bias tensor '" + std::string(name) + "' must be FP32"};
    }
    const bool valid_shape =
        (t->rows == expected_dim && t->cols == 1U) || (t->rows == 1U && t->cols == expected_dim);
    if (!valid_shape || t->fp32_data.size() != expected_dim) {
        return Error{ErrorCode::schema_mismatch, "SXM bias tensor '" + std::string(name) + "' shape or size mismatch"};
    }
    for (const float v : t->fp32_data) {
        if (!std::isfinite(v)) {
            return Error{ErrorCode::schema_mismatch, "SXM bias tensor '" + std::string(name) + "' contains non-finite value"};
        }
    }
    return std::monostate{};
}

}

Result<MicroModelRunner> MicroModelRunner::create(SxmModel model) {
    if (model.num_features == 0U || model.num_classes == 0U) {
        return Error{ErrorCode::schema_mismatch, "SXM model num_features and num_classes must be positive"};
    }
    if (model.kind == SxmModelKind::mlp_classifier && model.hidden_dim == 0U) {
        return Error{ErrorCode::schema_mismatch, "SXM mlp_classifier requires hidden_dim > 0"};
    }
    if (model.kind == SxmModelKind::linear_classifier) {
        if (model.hidden_dim != 0U) {
            return Error{ErrorCode::schema_mismatch, "SXM linear_classifier requires hidden_dim == 0"};
        }
        if (model.find_tensor("w1") != nullptr || model.find_tensor("b1") != nullptr) {
            return Error{ErrorCode::schema_mismatch, "SXM linear_classifier must not contain w1 or b1 tensors"};
        }
    }
    const std::uint32_t l0_out = (model.hidden_dim > 0U) ? model.hidden_dim : model.num_classes;
    auto st_w0 = validate_weight_tensor(model.find_tensor("w0"), "w0", l0_out, model.num_features);
    if (!st_w0) {
        return st_w0.error();
    }
    auto st_b0 = validate_bias_tensor(model.find_tensor("b0"), "b0", l0_out);
    if (!st_b0) {
        return st_b0.error();
    }
    if (model.hidden_dim > 0U) {
        auto st_w1 = validate_weight_tensor(model.find_tensor("w1"), "w1", model.num_classes, model.hidden_dim);
        if (!st_w1) {
            return st_w1.error();
        }
        auto st_b1 = validate_bias_tensor(model.find_tensor("b1"), "b1", model.num_classes);
        if (!st_b1) {
            return st_b1.error();
        }
    }
    return MicroModelRunner(std::move(model));
}

Result<std::vector<float>> MicroModelRunner::predict_logits(std::span<const float> features) const {
    if (features.size() != model_.num_features) {
        return Error{ErrorCode::invalid_argument, "input feature vector length mismatch"};
    }
    const auto* w0 = model_.find_tensor("w0");
    const auto* b0 = model_.find_tensor("b0");
    if (model_.hidden_dim == 0U) {
        std::vector<float> logits(model_.num_classes, 0.0F);
        auto st = linear_forward(features, *w0, b0, logits);
        if (!st) {
            return st.error();
        }
        return logits;
    }
    std::vector<float> hidden(model_.hidden_dim, 0.0F);
    auto st0 = linear_forward(features, *w0, b0, hidden);
    if (!st0) {
        return st0.error();
    }
    relu_inplace(hidden);
    const auto* w1 = model_.find_tensor("w1");
    const auto* b1 = model_.find_tensor("b1");
    std::vector<float> logits(model_.num_classes, 0.0F);
    auto st1 = linear_forward(hidden, *w1, b1, logits);
    if (!st1) {
        return st1.error();
    }
    return logits;
}

Result<std::vector<float>> MicroModelRunner::predict_probabilities(
    std::span<const float> features) const {
    auto logits_res = predict_logits(features);
    if (!logits_res) {
        return logits_res.error();
    }
    auto probs = std::move(logits_res).value();
    if (probs.size() == 1U) {
        probs[0] = sigmoid(probs[0]);
    } else {
        softmax_inplace(probs);
    }
    return probs;
}

Result<float> MicroModelRunner::predict_binary_probability(std::span<const float> features) const {
    if (model_.num_classes != 1U) {
        return Error{ErrorCode::schema_mismatch, "binary probability requires num_classes == 1"};
    }
    auto logits_res = predict_logits(features);
    if (!logits_res) {
        return logits_res.error();
    }
    const auto& logits = logits_res.value();
    if (logits.size() != 1U) {
        return Error{ErrorCode::schema_mismatch, "binary probability requires 1 output logit"};
    }
    return sigmoid(logits[0]);
}

}

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "sentinel/micro_ml/sxm_format.hpp"
#include "sentinel/upstream/error.hpp"

namespace sentinel::micro_ml {

inline constexpr std::size_t kMathCherryV6CalibSize = 8U;
inline constexpr std::size_t kMathCherryV6CalibCrcShift = 0U;
inline constexpr std::size_t kMathCherryV6CalibDocKeepThreshold = 1U;
inline constexpr std::size_t kMathCherryV6CalibRhoSubmod = 2U;
inline constexpr std::size_t kMathCherryV6CalibCrcAlpha = 3U;
inline constexpr std::size_t kMathCherryV6CalibValMissRisk = 4U;
inline constexpr std::size_t kMathCherryV6CalibUseTreeDp = 5U;
inline constexpr std::size_t kMathCherryV6CalibUseSubmod = 6U;
inline constexpr std::size_t kMathCherryV6CalibMediaCoherenceBonus = 7U;

inline constexpr std::uint8_t kCherryFlagHeading = 1U << 0U;
inline constexpr std::uint8_t kCherryFlagProse = 1U << 1U;
inline constexpr std::uint8_t kCherryFlagCode = 1U << 2U;
inline constexpr std::uint8_t kCherryFlagTable = 1U << 3U;
inline constexpr std::uint8_t kCherryFlagMedia = 1U << 4U;
inline constexpr std::uint8_t kCherryFlagProtected =
    kCherryFlagHeading | kCherryFlagCode | kCherryFlagTable | kCherryFlagMedia;

struct MathTreeBpOutput {
    double log_z{0.0};
    std::vector<double> node_marginals{};
    std::vector<double> log_marg0{};
    std::vector<double> log_marg1{};
    std::vector<double> edge_disagree{};
    std::vector<double> q00{};
    std::vector<double> q01{};
    std::vector<double> q10{};
    std::vector<double> q11{};
    std::vector<double> r0{};
    std::vector<double> r1{};
};

[[nodiscard]] float solve_math_v5_tree_map_dp(
    std::uint32_t num_nodes,
    std::span<const std::uint32_t> parent_of,
    std::span<const double> phi,
    std::span<const double> gamma,
    std::vector<std::uint8_t>& out_z);

[[nodiscard]] MathTreeBpOutput solve_math_v5_tree_bp(
    std::uint32_t num_nodes,
    std::span<const std::uint32_t> parent_of,
    std::span<const double> phi,
    std::span<const double> gamma,
    std::span<const std::int8_t> clamp = {});

struct MathCherryV6Dims {
    std::uint32_t node_features{64U};
    std::uint32_t node_hidden1{96U};
    std::uint32_t node_hidden2{48U};
    std::uint32_t edge_features{8U};
    std::uint32_t edge_hidden{16U};
    std::uint32_t doc_posterior_features{28U};
    std::uint32_t doc_hidden{24U};
    std::uint32_t doc_outputs{4U};
};

struct MathCherryV6NodeInput {
    std::vector<float> features{};
    std::array<std::uint64_t, 4> submod_sig{0ULL, 0ULL, 0ULL, 0ULL};
    float token_mass{1.0F};
    float info_entropy{0.0F};
    std::uint8_t flags{0U};
};

struct MathCherryV6TreeEdge {
    std::uint32_t parent_node{0U};
    std::uint32_t child_node{0U};
    std::array<float, 8> features{};
};

struct MathCherryV6DocInput {
    std::vector<MathCherryV6NodeInput> nodes{};
    std::uint32_t num_tree_nodes{0U};
    std::vector<std::uint32_t> leaf_tree_node{};
    std::vector<MathCherryV6TreeEdge> tree_edges{};
    std::vector<float> doc_meta_features{};
};

struct MathCherryV6Params {
    MathCherryV6Dims dims{};
    std::vector<float> node_w1{};
    std::vector<float> node_b1{};
    std::vector<float> node_w2{};
    std::vector<float> node_b2{};
    std::vector<float> node_w3{};
    std::vector<float> node_b3{};
    std::vector<float> edge_w1{};
    std::vector<float> edge_b1{};
    std::vector<float> edge_w2{};
    std::vector<float> edge_b2{};
    std::vector<float> doc_w1{};
    std::vector<float> doc_b1{};
    std::vector<float> doc_w2{};
    std::vector<float> doc_b2{};
    std::vector<float> calib{};

    void resize_zero(const MathCherryV6Dims& d);
    void zero_values() noexcept;
};

struct MathCherryV6Pred {
    std::vector<float> keep_logits{};
    std::vector<float> effective_logits{};
    std::vector<float> keep_marginals{};
    std::vector<std::uint8_t> kept_mask{};
    float net_info_surplus{0.0F};
    float worth_logit{0.0F};
    float doc_keep_prob{0.0F};
    bool doc_worth_retaining{false};
    std::array<float, 3> coarse_logits{0.0F, 0.0F, 0.0F};
    std::uint32_t coarse_class{0U};
};

[[nodiscard]] Result<std::monostate> validate_math_cherry_v6_dims(const MathCherryV6Dims& dims);

[[nodiscard]] Result<std::monostate> validate_math_cherry_v6_tree(
    const MathCherryV6DocInput& doc,
    std::vector<std::uint32_t>* out_parent_of = nullptr,
    std::vector<std::uint32_t>* out_edge_idx_of = nullptr);

void apply_math_cherry_v6_submod_suppression(
    std::span<const MathCherryV6NodeInput> nodes,
    std::span<const float> s_keep,
    float rho_submod,
    std::vector<float>& out_s_eff);

void build_math_cherry_v6_doc_posterior_features(
    const MathCherryV6DocInput& doc,
    std::span<const float> s_keep,
    std::span<const float> keep_marginals,
    std::span<const std::uint8_t> kept_mask,
    std::span<const std::uint8_t> node_z,
    float net_info_surplus,
    std::span<float> out_16);

[[nodiscard]] Result<SxmModel> export_math_cherry_v6_model(
    const MathCherryV6Params& params,
    std::uint64_t schema_hash,
    const std::vector<std::string>& class_names,
    bool quantize_int8);

[[nodiscard]] Result<MathCherryV6Params> dequantize_math_cherry_v6_model(const SxmModel& model);

class MathCherryV6Runner {
public:
    [[nodiscard]] static Result<MathCherryV6Runner> create(SxmModel model);
    [[nodiscard]] const SxmModel& model() const noexcept { return model_; }
    [[nodiscard]] const MathCherryV6Dims& dims() const noexcept { return dims_; }
    [[nodiscard]] Result<MathCherryV6Pred> predict(const MathCherryV6DocInput& doc) const;

private:
    MathCherryV6Runner(SxmModel model, MathCherryV6Dims dims)
        : model_(std::move(model)), dims_(dims) {}

    SxmModel model_{};
    MathCherryV6Dims dims_{};
};

}

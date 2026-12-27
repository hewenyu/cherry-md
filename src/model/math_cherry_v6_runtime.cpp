#include "sentinel/micro_ml/math_cherry_v6.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "sentinel/micro_ml/runtime.hpp"

namespace sentinel::micro_ml {

namespace {

constexpr std::uint32_t kMaxCherryTreeNodes = 1U << 20U;

double softplus_d(double x) noexcept {
    return (x > 0.0) ? (x + std::log1p(std::exp(-x))) : std::log1p(std::exp(x));
}

void lse2_log_probs(
    double a,
    double b,
    double& out_lse,
    double& out_log_pa,
    double& out_log_pb,
    double& out_pa,
    double& out_pb) noexcept {
    const double neg_inf = -std::numeric_limits<double>::infinity();
    const bool a_fin = std::isfinite(a);
    const bool b_fin = std::isfinite(b);
    if (!a_fin && !b_fin) {
        out_lse = neg_inf;
        out_log_pa = neg_inf;
        out_log_pb = neg_inf;
        out_pa = 0.0;
        out_pb = 0.0;
        return;
    }
    if (!a_fin) {
        out_lse = b;
        out_log_pa = neg_inf;
        out_log_pb = 0.0;
        out_pa = 0.0;
        out_pb = 1.0;
        return;
    }
    if (!b_fin) {
        out_lse = a;
        out_log_pa = 0.0;
        out_log_pb = neg_inf;
        out_pa = 1.0;
        out_pb = 0.0;
        return;
    }
    const double diff = b - a;
    out_lse = (a >= b) ? (a + std::log1p(std::exp(diff))) : (b + std::log1p(std::exp(-diff)));
    out_log_pa = -softplus_d(diff);
    out_log_pb = -softplus_d(-diff);
    out_pa = std::exp(out_log_pa);
    out_pb = std::exp(out_log_pb);
}

float sigmoid_f(float x) noexcept {
    if (x >= 0.0F) {
        return 1.0F / (1.0F + std::exp(-x));
    }
    const float z = std::exp(x);
    return z / (1.0F + z);
}

void silu_inplace(std::span<float> v) noexcept {
    for (float& x : v) {
        x *= sigmoid_f(x);
    }
}

Result<std::monostate> check_mat(
    const SxmTensor* t, std::string_view name, std::uint32_t rows, std::uint32_t cols, bool allow_int8) {
    if (t == nullptr) return Error{ErrorCode::schema_mismatch, "missing cherry_v6 tensor: " + std::string(name)};
    if (t->rows != rows || t->cols != cols) {
        return Error{ErrorCode::schema_mismatch, "shape mismatch for cherry_v6 tensor: " + std::string(name)};
    }
    const std::uint64_t elems = static_cast<std::uint64_t>(rows) * static_cast<std::uint64_t>(cols);
    if (t->dtype == SxmTensorDType::fp32) {
        if (t->fp32_data.size() != elems) {
            return Error{ErrorCode::schema_mismatch, "FP32 buffer mismatch: " + std::string(name)};
        }
        for (const float v : t->fp32_data) {
            if (!std::isfinite(v)) return Error{ErrorCode::schema_mismatch, "non-finite FP32 value: " + std::string(name)};
        }
        return std::monostate{};
    }
    if (allow_int8 && t->dtype == SxmTensorDType::int8_per_row) {
        if (t->int8_data.size() != elems || t->row_scales.size() != rows) {
            return Error{ErrorCode::schema_mismatch, "INT8 buffer mismatch: " + std::string(name)};
        }
        for (const float sc : t->row_scales) {
            if (!std::isfinite(sc) || sc <= 0.0F) {
                return Error{ErrorCode::schema_mismatch, "invalid INT8 scale: " + std::string(name)};
            }
        }
        return std::monostate{};
    }
    return Error{ErrorCode::schema_mismatch, "unsupported dtype for cherry_v6 tensor: " + std::string(name)};
}

Result<std::monostate> check_vec(const SxmTensor* t, std::string_view name, std::uint32_t dim) {
    if (t == nullptr) return Error{ErrorCode::schema_mismatch, "missing cherry_v6 vector: " + std::string(name)};
    if (t->dtype != SxmTensorDType::fp32) {
        return Error{ErrorCode::schema_mismatch, "cherry_v6 vector must be FP32: " + std::string(name)};
    }
    const bool ok = (t->rows == dim && t->cols == 1U) || (t->rows == 1U && t->cols == dim);
    if (!ok || t->fp32_data.size() != dim) {
        return Error{ErrorCode::schema_mismatch, "cherry_v6 vector shape mismatch: " + std::string(name)};
    }
    for (const float v : t->fp32_data) {
        if (!std::isfinite(v)) return Error{ErrorCode::schema_mismatch, "non-finite cherry_v6 vector value: " + std::string(name)};
    }
    return std::monostate{};
}

void linear_fast(std::span<const float> in, const SxmTensor& w, const SxmTensor* b, std::span<float> out) noexcept {
    const std::span<const float> bspan = (b != nullptr) ? std::span<const float>(b->fp32_data) : std::span<const float>{};
    if (w.dtype == SxmTensorDType::fp32) {
        linear_forward_fp32(in, w.fp32_data, bspan, w.rows, w.cols, out);
    } else {
        linear_forward_int8(in, w.int8_data, w.row_scales, bspan, w.rows, w.cols, out);
    }
}

bool dequant_vec(const SxmTensor* t, std::vector<float>& dst) {
    if (t == nullptr) return false;
    const std::size_t elems = static_cast<std::size_t>(t->rows) * static_cast<std::size_t>(t->cols);
    if (dst.size() != elems) return false;
    if (t->dtype == SxmTensorDType::fp32) {
        if (t->fp32_data.size() != elems) return false;
        std::memcpy(dst.data(), t->fp32_data.data(), elems * sizeof(float));
        return true;
    }
    if (t->dtype == SxmTensorDType::int8_per_row) {
        if (t->int8_data.size() != elems || t->row_scales.size() != t->rows) return false;
        for (std::uint32_t r = 0U; r < t->rows; ++r) {
            const float sc = t->row_scales[r];
            const std::size_t off = static_cast<std::size_t>(r) * t->cols;
            for (std::uint32_t c = 0U; c < t->cols; ++c) {
                dst[off + c] = static_cast<float>(t->int8_data[off + c]) * sc;
            }
        }
        return true;
    }
    return false;
}

Result<MathCherryV6Dims> extract_and_validate_dims(const SxmModel& m) {
    if (m.kind != SxmModelKind::math_cherry_v6) {
        return Error{ErrorCode::schema_mismatch, "SXM model kind must be math_cherry_v6"};
    }
    if (m.num_features == 0U || m.num_classes != 3U || m.hidden_dim == 0U) {
        return Error{ErrorCode::schema_mismatch, "invalid math_cherry_v6 base header dimensions"};
    }
    std::unordered_set<std::string_view> seen_names;
    seen_names.reserve(m.tensors.size() * 2U + 1U);
    for (const auto& t : m.tensors) {
        if (!seen_names.insert(t.name).second) {
            return Error{ErrorCode::schema_mismatch, "duplicate cherry_v6 tensor name: " + t.name};
        }
    }
    const auto* nw1 = m.find_tensor("node_w1");
    const auto* nw2 = m.find_tensor("node_w2");
    const auto* nw3 = m.find_tensor("node_w3");
    const auto* ew1 = m.find_tensor("edge_w1");
    const auto* ew2 = m.find_tensor("edge_w2");
    const auto* dw1 = m.find_tensor("doc_w1");
    const auto* dw2 = m.find_tensor("doc_w2");
    const auto* calib = m.find_tensor("calib");
    if (!nw1 || !nw2 || !nw3 || !ew1 || !ew2 || !dw1 || !dw2 || !calib) {
        return Error{ErrorCode::schema_mismatch, "math_cherry_v6 missing required core tensors"};
    }

    MathCherryV6Dims d;
    d.node_features = nw1->cols;
    d.node_hidden1 = nw1->rows;
    d.node_hidden2 = nw2->rows;
    d.edge_features = ew1->cols;
    d.edge_hidden = ew1->rows;
    d.doc_posterior_features = dw1->cols;
    d.doc_hidden = dw1->rows;
    d.doc_outputs = dw2->rows;

    if (d.node_features != m.num_features || d.node_hidden1 != m.hidden_dim) {
        return Error{ErrorCode::schema_mismatch, "math_cherry_v6 header/tensor dimension mismatch"};
    }
    if (auto dv = validate_math_cherry_v6_dims(d); !dv) {
        return Error{ErrorCode::schema_mismatch, dv.error().message};
    }

    struct MatSpec { const char* name; std::uint32_t rows; std::uint32_t cols; };
    const std::array<MatSpec, 7> mats{{
        {"node_w1", d.node_hidden1, d.node_features},
        {"node_w2", d.node_hidden2, d.node_hidden1},
        {"node_w3", 1U, d.node_hidden2},
        {"edge_w1", d.edge_hidden, d.edge_features},
        {"edge_w2", 1U, d.edge_hidden},
        {"doc_w1", d.doc_hidden, d.doc_posterior_features},
        {"doc_w2", d.doc_outputs, d.doc_hidden},
    }};
    for (const auto& sp : mats) {
        if (auto s = check_mat(m.find_tensor(sp.name), sp.name, sp.rows, sp.cols, true); !s) return s.error();
    }

    struct VecSpec { const char* name; std::uint32_t dim; };
    const std::array<VecSpec, 8> vecs{{
        {"node_b1", d.node_hidden1},
        {"node_b2", d.node_hidden2},
        {"node_b3", 1U},
        {"edge_b1", d.edge_hidden},
        {"edge_b2", 1U},
        {"doc_b1", d.doc_hidden},
        {"doc_b2", d.doc_outputs},
        {"calib", static_cast<std::uint32_t>(kMathCherryV6CalibSize)},
    }};
    for (const auto& sp : vecs) {
        if (auto s = check_vec(m.find_tensor(sp.name), sp.name, sp.dim); !s) return s.error();
    }
    if (m.tensors.size() != mats.size() + vecs.size()) {
        return Error{ErrorCode::schema_mismatch, "unexpected extra tensors in math_cherry_v6 model"};
    }
    return d;
}

}

Result<std::monostate> validate_math_cherry_v6_dims(const MathCherryV6Dims& d) {
    if (d.node_features == 0U || d.node_hidden1 == 0U || d.node_hidden2 == 0U ||
        d.edge_hidden == 0U || d.doc_hidden == 0U) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 dimensions must be non-zero"};
    }
    if (d.edge_features != 8U) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 edge_features must be 8"};
    }
    if (d.doc_posterior_features < 16U) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 doc_posterior_features must be >= 16"};
    }
    if (d.doc_outputs != 4U) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 doc_outputs must be 4"};
    }
    return std::monostate{};
}

Result<std::monostate> validate_math_cherry_v6_tree(
    const MathCherryV6DocInput& doc,
    std::vector<std::uint32_t>* out_parent_of,
    std::vector<std::uint32_t>* out_edge_idx_of) {
    if (out_parent_of != nullptr) out_parent_of->clear();
    if (out_edge_idx_of != nullptr) out_edge_idx_of->clear();
    const std::size_t T = doc.nodes.size();
    if (doc.leaf_tree_node.size() != T) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 leaf_tree_node size mismatch"};
    }
    if (doc.num_tree_nodes > kMaxCherryTreeNodes) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 num_tree_nodes exceeds limit"};
    }
    if (T == 0U) {
        if (doc.num_tree_nodes == 0U) {
            if (!doc.tree_edges.empty()) {
                return Error{ErrorCode::invalid_argument, "math_cherry_v6 tree_edges must be empty when num_tree_nodes is 0"};
            }
            return std::monostate{};
        }
    } else if (doc.num_tree_nodes == 0U) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 num_tree_nodes out of range"};
    }
    for (const std::uint32_t u : doc.leaf_tree_node) {
        if (u >= doc.num_tree_nodes) {
            return Error{ErrorCode::invalid_argument, "math_cherry_v6 leaf_tree_node out of range"};
        }
    }
    if (doc.tree_edges.size() != static_cast<std::size_t>(doc.num_tree_nodes - 1U)) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 tree_edges count must equal num_tree_nodes - 1"};
    }
    std::vector<std::uint8_t> seen(doc.num_tree_nodes, 0U);
    seen[0U] = 1U;
    std::vector<std::uint32_t> parent_of(doc.num_tree_nodes, 0U);
    std::vector<std::uint32_t> edge_idx_of(doc.num_tree_nodes, std::numeric_limits<std::uint32_t>::max());
    for (std::size_t ei = 0U; ei < doc.tree_edges.size(); ++ei) {
        const auto& e = doc.tree_edges[ei];
        if (e.child_node == 0U || e.child_node >= doc.num_tree_nodes ||
            e.parent_node >= e.child_node || seen[e.child_node] != 0U) {
            return Error{ErrorCode::invalid_argument, "math_cherry_v6 invalid rooted preorder tree edge"};
        }
        seen[e.child_node] = 1U;
        parent_of[e.child_node] = e.parent_node;
        edge_idx_of[e.child_node] = static_cast<std::uint32_t>(ei);
    }
    if (out_parent_of != nullptr) *out_parent_of = std::move(parent_of);
    if (out_edge_idx_of != nullptr) *out_edge_idx_of = std::move(edge_idx_of);
    return std::monostate{};
}

void apply_math_cherry_v6_submod_suppression(
    std::span<const MathCherryV6NodeInput> nodes,
    std::span<const float> s_keep,
    float rho_submod,
    std::vector<float>& out_s_eff) {
    const std::size_t T = nodes.size();
    out_s_eff.assign(s_keep.begin(), s_keep.end());
    if (T == 0U || rho_submod <= 0.0F) return;

    std::vector<std::size_t> order(T);
    std::iota(order.begin(), order.end(), 0U);
    std::vector<float> prio(T, 0.0F);
    for (std::size_t t = 0U; t < T; ++t) {
        prio[t] = s_keep[t] / std::log(2.0F + std::max(1.0F, nodes[t].token_mass));
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return prio[a] > prio[b]; });

    std::unordered_set<std::uint64_t> active;
    active.reserve(T * 4U);
    for (const std::size_t t : order) {
        const bool is_protected = (nodes[t].flags & kCherryFlagProtected) != 0U;
        if (is_protected) {
            out_s_eff[t] = s_keep[t];
            if (s_keep[t] > 0.0F) {
                for (const std::uint64_t sig : nodes[t].submod_sig) {
                    if (sig != 0ULL) active.insert(sig);
                }
            }
            continue;
        }
        std::uint32_t k = 0U;
        std::uint32_t hit = 0U;
        for (const std::uint64_t sig : nodes[t].submod_sig) {
            if (sig == 0ULL) continue;
            ++k;
            if (active.find(sig) != active.end()) ++hit;
        }
        const float s_eff = (k > 0U && hit > 0U)
            ? (s_keep[t] - rho_submod * (static_cast<float>(hit) / static_cast<float>(k)))
            : s_keep[t];
        out_s_eff[t] = s_eff;
        if (s_eff > 0.0F) {
            for (const std::uint64_t sig : nodes[t].submod_sig) {
                if (sig != 0ULL) active.insert(sig);
            }
        }
    }
}

void build_math_cherry_v6_doc_posterior_features(
    const MathCherryV6DocInput& doc,
    std::span<const float> s_keep,
    std::span<const float> keep_marginals,
    std::span<const std::uint8_t> kept_mask,
    std::span<const std::uint8_t> node_z,
    float net_info_surplus,
    std::span<float> out_16) {
    std::fill(out_16.begin(), out_16.end(), 0.0F);
    const std::size_t T = doc.nodes.size();
    if (T == 0U || out_16.size() < 16U) return;

    double total_tok = 0.0;
    double kept_tok = 0.0;
    double ent_sum = 0.0;
    double h_tok = 0.0;
    double p_tok = 0.0;
    double c_tok = 0.0;
    double tbl_tok = 0.0;
    double sum_marg = 0.0;
    float max_marg = 0.0F;
    std::size_t kept_items = 0U;
    std::size_t marg_gt_half = 0U;

    std::vector<float> top_s(s_keep.begin(), s_keep.end());
    const std::size_t top_k = std::min<std::size_t>(5U, T);
    std::partial_sort(
        top_s.begin(),
        top_s.begin() + static_cast<std::ptrdiff_t>(top_k),
        top_s.end(),
        std::greater<float>());
    double top5_mean = 0.0;
    for (std::size_t i = 0U; i < top_k; ++i) top5_mean += static_cast<double>(top_s[i]);
    top5_mean /= static_cast<double>(top_k);

    for (std::size_t t = 0U; t < T; ++t) {
        const double mass = static_cast<double>(std::max(1.0F, doc.nodes[t].token_mass));
        total_tok += mass;
        const float pm = keep_marginals[t];
        sum_marg += static_cast<double>(pm);
        max_marg = std::max(max_marg, pm);
        if (pm > 0.5F) ++marg_gt_half;
        if (kept_mask[t] != 0U) {
            ++kept_items;
            kept_tok += mass;
            ent_sum += mass * static_cast<double>(doc.nodes[t].info_entropy);
            const std::uint8_t fl = doc.nodes[t].flags;
            if ((fl & kCherryFlagHeading) != 0U) h_tok += mass;
            if ((fl & kCherryFlagProse) != 0U) p_tok += mass;
            if ((fl & kCherryFlagCode) != 0U) c_tok += mass;
            if ((fl & kCherryFlagTable) != 0U) tbl_tok += mass;
        }
    }

    std::size_t cut_edges = 0U;
    if (!node_z.empty()) {
        for (const auto& e : doc.tree_edges) {
            if (e.parent_node < node_z.size() && e.child_node < node_z.size() &&
                node_z[e.parent_node] != node_z[e.child_node]) {
                ++cut_edges;
            }
        }
    }
    const double den = std::max(1.0, kept_tok);
    out_16[0U] = std::log1p(std::max(0.0F, net_info_surplus));
    out_16[1U] = static_cast<float>(std::log1p(kept_tok));
    out_16[2U] = static_cast<float>(kept_tok / std::max(1.0, total_tok));
    out_16[3U] = std::log1p(static_cast<float>(kept_items));
    out_16[4U] = static_cast<float>(kept_items) / static_cast<float>(T);
    out_16[5U] = static_cast<float>(sum_marg / static_cast<double>(T));
    out_16[6U] = max_marg;
    out_16[7U] = static_cast<float>(ent_sum / den);
    out_16[8U] = static_cast<float>(p_tok / den);
    out_16[9U] = static_cast<float>(c_tok / den);
    out_16[10U] = static_cast<float>(tbl_tok / den);
    out_16[11U] = static_cast<float>(h_tok / den);
    out_16[12U] = static_cast<float>(marg_gt_half) / static_cast<float>(T);
    out_16[13U] = static_cast<float>(top5_mean);
    out_16[14U] = doc.tree_edges.empty()
        ? 0.0F
        : static_cast<float>(cut_edges) / static_cast<float>(doc.tree_edges.size());
    out_16[15U] = std::log1p(static_cast<float>(T));
}

void MathCherryV6Params::resize_zero(const MathCherryV6Dims& d) {
    if (auto st = validate_math_cherry_v6_dims(d); !st) {
#if defined(__cpp_exceptions)
        throw std::invalid_argument(st.error().message);
#else
        std::abort();
#endif
    }
    MathCherryV6Params next;
    next.dims = d;
    next.node_w1.assign(static_cast<std::size_t>(d.node_hidden1) * d.node_features, 0.0F);
    next.node_b1.assign(d.node_hidden1, 0.0F);
    next.node_w2.assign(static_cast<std::size_t>(d.node_hidden2) * d.node_hidden1, 0.0F);
    next.node_b2.assign(d.node_hidden2, 0.0F);
    next.node_w3.assign(d.node_hidden2, 0.0F);
    next.node_b3.assign(1U, 0.0F);
    next.edge_w1.assign(static_cast<std::size_t>(d.edge_hidden) * d.edge_features, 0.0F);
    next.edge_b1.assign(d.edge_hidden, 0.0F);
    next.edge_w2.assign(d.edge_hidden, 0.0F);
    next.edge_b2.assign(1U, 0.0F);
    next.doc_w1.assign(static_cast<std::size_t>(d.doc_hidden) * d.doc_posterior_features, 0.0F);
    next.doc_b1.assign(d.doc_hidden, 0.0F);
    next.doc_w2.assign(static_cast<std::size_t>(d.doc_outputs) * d.doc_hidden, 0.0F);
    next.doc_b2.assign(d.doc_outputs, 0.0F);
    next.calib.assign(kMathCherryV6CalibSize, 0.0F);
    next.calib[kMathCherryV6CalibDocKeepThreshold] = 0.5F;
    next.calib[kMathCherryV6CalibUseTreeDp] = 1.0F;
    next.calib[kMathCherryV6CalibUseSubmod] = 1.0F;
    *this = std::move(next);
}

void MathCherryV6Params::zero_values() noexcept {
    auto z = [](std::vector<float>& v) { std::fill(v.begin(), v.end(), 0.0F); };
    z(node_w1); z(node_b1); z(node_w2); z(node_b2); z(node_w3); z(node_b3);
    z(edge_w1); z(edge_b1); z(edge_w2); z(edge_b2);
    z(doc_w1); z(doc_b1); z(doc_w2); z(doc_b2);
    z(calib);
}

Result<SxmModel> export_math_cherry_v6_model(
    const MathCherryV6Params& p,
    std::uint64_t schema_hash,
    const std::vector<std::string>& class_names,
    bool quantize_int8) {
    if (auto st = validate_math_cherry_v6_dims(p.dims); !st) return st.error();
    const auto& d = p.dims;
    auto check_buf = [](const char* name, const std::vector<float>& data, std::size_t expected) -> Result<std::monostate> {
        if (data.size() != expected) {
            return Error{ErrorCode::invalid_argument, std::string("math_cherry_v6 buffer size mismatch: ") + name};
        }
        for (const float v : data) {
            if (!std::isfinite(v)) {
                return Error{ErrorCode::invalid_argument, std::string("math_cherry_v6 non-finite parameter: ") + name};
            }
        }
        return std::monostate{};
    };
    if (auto s = check_buf("node_w1", p.node_w1, static_cast<std::size_t>(d.node_hidden1) * d.node_features); !s) return s.error();
    if (auto s = check_buf("node_b1", p.node_b1, d.node_hidden1); !s) return s.error();
    if (auto s = check_buf("node_w2", p.node_w2, static_cast<std::size_t>(d.node_hidden2) * d.node_hidden1); !s) return s.error();
    if (auto s = check_buf("node_b2", p.node_b2, d.node_hidden2); !s) return s.error();
    if (auto s = check_buf("node_w3", p.node_w3, d.node_hidden2); !s) return s.error();
    if (auto s = check_buf("node_b3", p.node_b3, 1U); !s) return s.error();
    if (auto s = check_buf("edge_w1", p.edge_w1, static_cast<std::size_t>(d.edge_hidden) * d.edge_features); !s) return s.error();
    if (auto s = check_buf("edge_b1", p.edge_b1, d.edge_hidden); !s) return s.error();
    if (auto s = check_buf("edge_w2", p.edge_w2, d.edge_hidden); !s) return s.error();
    if (auto s = check_buf("edge_b2", p.edge_b2, 1U); !s) return s.error();
    if (auto s = check_buf("doc_w1", p.doc_w1, static_cast<std::size_t>(d.doc_hidden) * d.doc_posterior_features); !s) return s.error();
    if (auto s = check_buf("doc_b1", p.doc_b1, d.doc_hidden); !s) return s.error();
    if (auto s = check_buf("doc_w2", p.doc_w2, static_cast<std::size_t>(d.doc_outputs) * d.doc_hidden); !s) return s.error();
    if (auto s = check_buf("doc_b2", p.doc_b2, d.doc_outputs); !s) return s.error();
    for (const float cv : p.calib) {
        if (!std::isfinite(cv)) {
            return Error{ErrorCode::invalid_argument, "math_cherry_v6 non-finite parameter: calib"};
        }
    }

    std::vector<float> calib_out = p.calib;
    if (calib_out.size() < kMathCherryV6CalibSize) calib_out.assign(kMathCherryV6CalibSize, 0.0F);
    calib_out.resize(kMathCherryV6CalibSize);

    SxmModel m;
    m.kind = SxmModelKind::math_cherry_v6;
    m.schema_hash = schema_hash;
    m.num_features = d.node_features;
    m.num_classes = 3U;
    m.hidden_dim = d.node_hidden1;
    m.class_names = class_names.empty()
        ? std::vector<std::string>{"html_article", "html_ecommerce", "unknown"}
        : class_names;

    auto add_mat = [&](const char* name, std::uint32_t r, std::uint32_t c, const std::vector<float>& data, bool q) {
        SxmTensor t{name, SxmTensorDType::fp32, r, c, data, {}, {}};
        m.tensors.push_back((q && quantize_int8) ? quantize_fp32_to_int8_per_row(t) : std::move(t));
    };
    auto add_vec = [&](const char* name, const std::vector<float>& data) {
        add_mat(name, static_cast<std::uint32_t>(data.size()), 1U, data, false);
    };

    add_mat("node_w1", d.node_hidden1, d.node_features, p.node_w1, true);
    add_vec("node_b1", p.node_b1);
    add_mat("node_w2", d.node_hidden2, d.node_hidden1, p.node_w2, true);
    add_vec("node_b2", p.node_b2);
    add_mat("node_w3", 1U, d.node_hidden2, p.node_w3, true);
    add_vec("node_b3", p.node_b3);
    add_mat("edge_w1", d.edge_hidden, d.edge_features, p.edge_w1, true);
    add_vec("edge_b1", p.edge_b1);
    add_mat("edge_w2", 1U, d.edge_hidden, p.edge_w2, true);
    add_vec("edge_b2", p.edge_b2);
    add_mat("doc_w1", d.doc_hidden, d.doc_posterior_features, p.doc_w1, true);
    add_vec("doc_b1", p.doc_b1);
    add_mat("doc_w2", d.doc_outputs, d.doc_hidden, p.doc_w2, true);
    add_vec("doc_b2", p.doc_b2);
    add_vec("calib", calib_out);
    return m;
}

Result<MathCherryV6Params> dequantize_math_cherry_v6_model(const SxmModel& m) {
    auto d_res = extract_and_validate_dims(m);
    if (!d_res) return d_res.error();
    MathCherryV6Params p;
    p.resize_zero(d_res.value());
    const bool ok =
        dequant_vec(m.find_tensor("node_w1"), p.node_w1) &&
        dequant_vec(m.find_tensor("node_b1"), p.node_b1) &&
        dequant_vec(m.find_tensor("node_w2"), p.node_w2) &&
        dequant_vec(m.find_tensor("node_b2"), p.node_b2) &&
        dequant_vec(m.find_tensor("node_w3"), p.node_w3) &&
        dequant_vec(m.find_tensor("node_b3"), p.node_b3) &&
        dequant_vec(m.find_tensor("edge_w1"), p.edge_w1) &&
        dequant_vec(m.find_tensor("edge_b1"), p.edge_b1) &&
        dequant_vec(m.find_tensor("edge_w2"), p.edge_w2) &&
        dequant_vec(m.find_tensor("edge_b2"), p.edge_b2) &&
        dequant_vec(m.find_tensor("doc_w1"), p.doc_w1) &&
        dequant_vec(m.find_tensor("doc_b1"), p.doc_b1) &&
        dequant_vec(m.find_tensor("doc_w2"), p.doc_w2) &&
        dequant_vec(m.find_tensor("doc_b2"), p.doc_b2) &&
        dequant_vec(m.find_tensor("calib"), p.calib);
    if (!ok) return Error{ErrorCode::schema_mismatch, "failed dequantizing math_cherry_v6 model"};
    return p;
}

Result<MathCherryV6Runner> MathCherryV6Runner::create(SxmModel model) {
    auto d_res = extract_and_validate_dims(model);
    if (!d_res) return d_res.error();
    return MathCherryV6Runner(std::move(model), d_res.value());
}

Result<MathCherryV6Pred> MathCherryV6Runner::predict(const MathCherryV6DocInput& doc) const {
    const std::uint32_t doc_meta_dim = dims_.doc_posterior_features - 16U;
    if (doc.doc_meta_features.size() != doc_meta_dim) {
        return Error{ErrorCode::invalid_argument, "math_cherry_v6 doc_meta_features size mismatch"};
    }
    std::vector<std::uint32_t> parent_of;
    std::vector<std::uint32_t> edge_idx_of;
    if (auto tv = validate_math_cherry_v6_tree(doc, &parent_of, &edge_idx_of); !tv) return tv.error();

    const std::size_t T = doc.nodes.size();
    for (const auto& nd : doc.nodes) {
        if (nd.features.size() != dims_.node_features) {
            return Error{ErrorCode::invalid_argument, "math_cherry_v6 node features size mismatch"};
        }
    }

    const auto& calib = model_.find_tensor("calib")->fp32_data;
    const float crc_shift = calib[kMathCherryV6CalibCrcShift];
    const float doc_keep_thr = calib[kMathCherryV6CalibDocKeepThreshold];
    const float rho_submod = calib[kMathCherryV6CalibRhoSubmod];
    const bool use_tree_dp = calib[kMathCherryV6CalibUseTreeDp] > 0.5F;
    const bool use_submod = calib[kMathCherryV6CalibUseSubmod] > 0.5F;
    const float media_bonus = calib[kMathCherryV6CalibMediaCoherenceBonus];

    MathCherryV6Pred out;
    std::vector<std::uint8_t> node_z;
    if (T > 0U) {
        const auto& nw1 = *model_.find_tensor("node_w1");
        const auto& nb1 = *model_.find_tensor("node_b1");
        const auto& nw2 = *model_.find_tensor("node_w2");
        const auto& nb2 = *model_.find_tensor("node_b2");
        const auto& nw3 = *model_.find_tensor("node_w3");
        const auto& nb3 = *model_.find_tensor("node_b3");

        out.keep_logits.resize(T, 0.0F);
        std::vector<float> h1(dims_.node_hidden1, 0.0F);
        std::vector<float> h2(dims_.node_hidden2, 0.0F);
        float y1 = 0.0F;
        for (std::size_t t = 0U; t < T; ++t) {
            linear_fast(doc.nodes[t].features, nw1, &nb1, h1);
            silu_inplace(h1);
            linear_fast(h1, nw2, &nb2, h2);
            silu_inplace(h2);
            linear_fast(h2, nw3, &nb3, std::span<float>(&y1, 1U));
            out.keep_logits[t] = y1;
        }

        if (use_submod && rho_submod > 0.0F) {
            apply_math_cherry_v6_submod_suppression(doc.nodes, out.keep_logits, rho_submod, out.effective_logits);
        } else {
            out.effective_logits = out.keep_logits;
        }

        const std::uint32_t V = doc.num_tree_nodes;
        std::vector<double> phi(V, 0.0);
        std::vector<double> gamma(V, 0.0);
        const double crc_shift_d = static_cast<double>(crc_shift);
        for (std::size_t t = 0U; t < T; ++t) {
            double bonus = 0.0;
            if (media_bonus != 0.0F && (doc.nodes[t].flags & kCherryFlagMedia) != 0U) {
                const bool prev_pos = (t > 0U && out.keep_logits[t - 1U] > 0.0F);
                const bool next_pos = (t + 1U < T && out.keep_logits[t + 1U] > 0.0F);
                if (prev_pos || next_pos) bonus = static_cast<double>(media_bonus);
            }
            const double eff_d = static_cast<double>(out.effective_logits[t]) + bonus - crc_shift_d;
            out.effective_logits[t] = static_cast<float>(eff_d);
            phi[doc.leaf_tree_node[t]] += eff_d;
        }

        if (use_tree_dp && V > 1U) {
            const auto& ew1 = *model_.find_tensor("edge_w1");
            const auto& eb1 = *model_.find_tensor("edge_b1");
            const auto& ew2 = *model_.find_tensor("edge_w2");
            const auto& eb2 = *model_.find_tensor("edge_b2");
            std::vector<float> eh(dims_.edge_hidden, 0.0F);
            float ez = 0.0F;
            for (std::uint32_t v = 1U; v < V; ++v) {
                const auto& ef = doc.tree_edges[edge_idx_of[v]].features;
                linear_fast(ef, ew1, &eb1, eh);
                silu_inplace(eh);
                linear_fast(eh, ew2, &eb2, std::span<float>(&ez, 1U));
                gamma[v] = softplus_d(static_cast<double>(ez));
            }
        }

        out.net_info_surplus = solve_math_v5_tree_map_dp(V, parent_of, phi, gamma, node_z);
        const MathTreeBpOutput bp = solve_math_v5_tree_bp(V, parent_of, phi, gamma);
        out.keep_marginals.resize(T);
        out.kept_mask.resize(T);
        for (std::size_t t = 0U; t < T; ++t) {
            const std::uint32_t u = doc.leaf_tree_node[t];
            out.keep_marginals[t] = static_cast<float>(bp.node_marginals[u]);
            out.kept_mask[t] = node_z[u];
        }
    }

    std::vector<float> doc_x(dims_.doc_posterior_features, 0.0F);
    build_math_cherry_v6_doc_posterior_features(
        doc, out.keep_logits, out.keep_marginals, out.kept_mask, node_z, out.net_info_surplus,
        std::span<float>(doc_x.data(), 16U));
    if (doc_meta_dim > 0U) {
        std::memcpy(doc_x.data() + 16U, doc.doc_meta_features.data(), doc_meta_dim * sizeof(float));
    }

    std::vector<float> dh(dims_.doc_hidden, 0.0F);
    linear_fast(doc_x, *model_.find_tensor("doc_w1"), model_.find_tensor("doc_b1"), dh);
    silu_inplace(dh);
    std::array<float, 4> dout{0.0F, 0.0F, 0.0F, 0.0F};
    linear_fast(dh, *model_.find_tensor("doc_w2"), model_.find_tensor("doc_b2"), dout);

    out.worth_logit = dout[0];
    out.doc_keep_prob = sigmoid_f(out.worth_logit);
    out.doc_worth_retaining = (out.doc_keep_prob >= doc_keep_thr);
    out.coarse_logits = {dout[1], dout[2], dout[3]};
    out.coarse_class = 0U;
    for (std::uint32_t c = 1U; c < 3U; ++c) {
        if (out.coarse_logits[c] > out.coarse_logits[out.coarse_class]) out.coarse_class = c;
    }
    return out;
}

float solve_math_v5_tree_map_dp(
    std::uint32_t num_nodes,
    std::span<const std::uint32_t> parent_of,
    std::span<const double> phi,
    std::span<const double> gamma,
    std::vector<std::uint8_t>& out_z) {
    out_z.assign(num_nodes, 0U);
    if (num_nodes == 0U) return 0.0F;
    std::vector<double> dp0(num_nodes, 0.0);
    std::vector<double> dp1(phi.begin(), phi.end());
    std::vector<std::uint8_t> ch1_p0(num_nodes, 0U);
    std::vector<std::uint8_t> ch1_p1(num_nodes, 0U);
    for (std::uint32_t v = num_nodes - 1U; v >= 1U; --v) {
        const std::uint32_t p = parent_of[v];
        const double g = gamma[v];
        const double v1_cut = dp1[v] - g;
        ch1_p0[v] = (v1_cut > dp0[v]) ? 1U : 0U;
        dp0[p] += std::max(dp0[v], v1_cut);
        const double v0_cut = dp0[v] - g;
        ch1_p1[v] = (dp1[v] > v0_cut) ? 1U : 0U;
        dp1[p] += std::max(v0_cut, dp1[v]);
    }
    out_z[0U] = (dp1[0U] > dp0[0U]) ? 1U : 0U;
    for (std::uint32_t v = 1U; v < num_nodes; ++v) {
        out_z[v] = (out_z[parent_of[v]] != 0U) ? ch1_p1[v] : ch1_p0[v];
    }
    return static_cast<float>(std::max(dp0[0U], dp1[0U]));
}

MathTreeBpOutput solve_math_v5_tree_bp(
    std::uint32_t num_nodes,
    std::span<const std::uint32_t> parent_of,
    std::span<const double> phi,
    std::span<const double> gamma,
    std::span<const std::int8_t> clamp) {
    MathTreeBpOutput out;
    if (num_nodes == 0U) return out;
    const double neg_inf = -std::numeric_limits<double>::infinity();
    std::vector<double> u0(num_nodes, 0.0);
    std::vector<double> u1(phi.begin(), phi.end());
    if (!clamp.empty()) {
        for (std::uint32_t v = 0U; v < num_nodes; ++v) {
            if (clamp[v] == 0) u1[v] = neg_inf;
            else if (clamp[v] == 1) u0[v] = neg_inf;
        }
    }
    out.node_marginals.assign(num_nodes, 0.0);
    out.log_marg0.assign(num_nodes, neg_inf);
    out.log_marg1.assign(num_nodes, neg_inf);
    out.edge_disagree.assign(num_nodes, 0.0);
    out.q00.assign(num_nodes, 0.0);
    out.q01.assign(num_nodes, 0.0);
    out.q10.assign(num_nodes, 0.0);
    out.q11.assign(num_nodes, 0.0);
    out.r0.assign(num_nodes, 0.0);
    out.r1.assign(num_nodes, 0.0);
    std::vector<double> log_q00(num_nodes, neg_inf);
    std::vector<double> log_q01(num_nodes, neg_inf);
    std::vector<double> log_q10(num_nodes, neg_inf);
    std::vector<double> log_q11(num_nodes, neg_inf);
    for (std::uint32_t v = num_nodes - 1U; v >= 1U; --v) {
        const std::uint32_t p = parent_of[v];
        const double g = gamma[v];
        double m0 = 0.0, m1 = 0.0;
        lse2_log_probs(u0[v], u1[v] - g, m0, log_q00[v], log_q01[v], out.q00[v], out.q01[v]);
        lse2_log_probs(u0[v] - g, u1[v], m1, log_q10[v], log_q11[v], out.q10[v], out.q11[v]);
        u0[p] += m0;
        u1[p] += m1;
    }
    double b0_root = 0.0;
    lse2_log_probs(u0[0U], u1[0U], out.log_z, out.log_marg0[0U], out.log_marg1[0U], b0_root, out.node_marginals[0U]);
    for (std::uint32_t v = 1U; v < num_nodes; ++v) {
        const std::uint32_t p = parent_of[v];
        double dummy_lp0 = 0.0, dummy_lp1 = 0.0, dummy_p0 = 0.0;
        lse2_log_probs(
            out.log_marg0[p] + log_q00[v],
            out.log_marg1[p] + log_q10[v],
            out.log_marg0[v], dummy_lp0, dummy_lp1, dummy_p0, out.r0[v]);
        lse2_log_probs(
            out.log_marg0[p] + log_q01[v],
            out.log_marg1[p] + log_q11[v],
            out.log_marg1[v], dummy_lp0, dummy_lp1, dummy_p0, out.r1[v]);
        out.node_marginals[v] = std::exp(out.log_marg1[v]);
        const double b0_p = std::exp(out.log_marg0[p]);
        const double b1_p = std::exp(out.log_marg1[p]);
        out.edge_disagree[v] = b0_p * out.q01[v] + b1_p * out.q10[v];
    }
    return out;
}

}

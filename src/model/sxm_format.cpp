#include "sentinel/micro_ml/sxm_format.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#if !defined(__wasm__)
#include <fstream>
#endif
#include <limits>
#include <string>
#include <vector>

#include "sentinel/upstream/sha256.hpp"

namespace sentinel::micro_ml {

namespace {

constexpr std::size_t kMaxSxmFileBytes = 128U * 1024U * 1024U;
constexpr std::uint32_t kMaxTensors = 256U;
constexpr std::uint32_t kMaxClasses = 4096U;
constexpr std::size_t kMaxNameLen = 256U;

void append_bytes(std::vector<std::byte>& out, const void* src, std::size_t len) {
    const auto* ptr = static_cast<const std::byte*>(src);
    out.insert(out.end(), ptr, ptr + len);
}

void append_u8(std::vector<std::byte>& out, std::uint8_t v) {
    out.push_back(static_cast<std::byte>(v));
}

void append_u32_le(std::vector<std::byte>& out, std::uint32_t v) {
    const std::array<std::byte, 4> b{
        static_cast<std::byte>(v & 0xFFU),
        static_cast<std::byte>((v >> 8U) & 0xFFU),
        static_cast<std::byte>((v >> 16U) & 0xFFU),
        static_cast<std::byte>((v >> 24U) & 0xFFU),
    };
    out.insert(out.end(), b.begin(), b.end());
}

void append_u64_le(std::vector<std::byte>& out, std::uint64_t v) {
    for (std::size_t i = 0U; i < 8U; ++i) {
        out.push_back(static_cast<std::byte>((v >> (8U * i)) & 0xFFULL));
    }
}

void append_f32_le(std::vector<std::byte>& out, float v) {
    std::uint32_t bits = 0U;
    std::memcpy(&bits, &v, sizeof(bits));
    append_u32_le(out, bits);
}

struct ByteReader {
    std::span<const std::byte> data{};
    std::size_t pos{0U};

    [[nodiscard]] bool has(std::size_t n) const noexcept {
        return n <= data.size() && pos <= data.size() - n;
    }

    [[nodiscard]] bool read_u8(std::uint8_t& out) noexcept {
        if (!has(1U)) return false;
        out = std::to_integer<std::uint8_t>(data[pos++]);
        return true;
    }

    [[nodiscard]] bool read_u32_le(std::uint32_t& out) noexcept {
        if (!has(4U)) return false;
        out = static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[pos])) |
              (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[pos + 1U])) << 8U) |
              (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[pos + 2U])) << 16U) |
              (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[pos + 3U])) << 24U);
        pos += 4U;
        return true;
    }

    [[nodiscard]] bool read_u64_le(std::uint64_t& out) noexcept {
        if (!has(8U)) return false;
        out = 0ULL;
        for (std::size_t i = 0U; i < 8U; ++i) {
            out |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[pos + i])) << (8U * i);
        }
        pos += 8U;
        return true;
    }

    [[nodiscard]] bool read_f32_le(float& out) noexcept {
        std::uint32_t bits = 0U;
        if (!read_u32_le(bits)) return false;
        std::memcpy(&out, &bits, sizeof(out));
        return std::isfinite(out);
    }

    [[nodiscard]] bool read_string(std::string& out) {
        std::uint32_t len = 0U;
        if (!read_u32_le(len) || len > kMaxNameLen || !has(len)) {
            return false;
        }
        out.resize(len);
        if (len > 0U) {
            std::memcpy(out.data(), data.data() + pos, len);
            pos += len;
        }
        return true;
    }
};

Result<std::monostate> validate_tensor(const SxmTensor& t) {
    if (t.name.empty() || t.name.size() > kMaxNameLen) {
        return Error{ErrorCode::invalid_argument, "invalid SXM tensor name"};
    }
    const std::uint64_t elems = static_cast<std::uint64_t>(t.rows) * static_cast<std::uint64_t>(t.cols);
    if (elems == 0ULL || elems > (16ULL * 1024ULL * 1024ULL)) {
        return Error{ErrorCode::invalid_argument, "invalid SXM tensor element count: " + t.name};
    }
    if (t.dtype == SxmTensorDType::fp32) {
        if (t.fp32_data.size() != elems) {
            return Error{ErrorCode::schema_mismatch, "FP32 tensor size mismatch: " + t.name};
        }
        for (const float v : t.fp32_data) {
            if (!std::isfinite(v)) {
                return Error{ErrorCode::invalid_argument, "non-finite FP32 value in tensor: " + t.name};
            }
        }
        return std::monostate{};
    }
    if (t.dtype == SxmTensorDType::int8_per_row) {
        if (t.int8_data.size() != elems || t.row_scales.size() != t.rows) {
            return Error{ErrorCode::schema_mismatch, "INT8 tensor size mismatch: " + t.name};
        }
        for (const float sc : t.row_scales) {
            if (!std::isfinite(sc) || sc <= 0.0F) {
                return Error{ErrorCode::invalid_argument, "invalid INT8 scale in tensor: " + t.name};
            }
        }
        return std::monostate{};
    }
    return Error{ErrorCode::unsupported, "unsupported SXM tensor dtype"};
}

}

const SxmTensor* SxmModel::find_tensor(std::string_view name) const noexcept {
    for (const auto& t : tensors) {
        if (t.name == name) {
            return &t;
        }
    }
    return nullptr;
}

SxmTensor quantize_fp32_to_int8_per_row(const SxmTensor& src) {
    SxmTensor q;
    q.name = src.name;
    q.dtype = SxmTensorDType::int8_per_row;
    q.rows = src.rows;
    q.cols = src.cols;
    q.int8_data.resize(static_cast<std::size_t>(src.rows) * static_cast<std::size_t>(src.cols));
    q.row_scales.resize(src.rows, 0.0F);
    constexpr float kMinNormalScale = std::numeric_limits<float>::min();
    for (std::uint32_t r = 0U; r < src.rows; ++r) {
        const std::size_t row_off = static_cast<std::size_t>(r) * static_cast<std::size_t>(src.cols);
        float max_abs = 0.0F;
        bool row_non_finite = false;
        for (std::uint32_t c = 0U; c < src.cols; ++c) {
            const float v = src.fp32_data[row_off + c];
            if (!std::isfinite(v)) {
                row_non_finite = true;
                break;
            }
            max_abs = std::max(max_abs, std::fabs(v));
        }
        if (row_non_finite) {
            q.row_scales[r] = std::numeric_limits<float>::quiet_NaN();
            for (std::uint32_t c = 0U; c < src.cols; ++c) {
                q.int8_data[row_off + c] = 0;
            }
            continue;
        }
        float scale = 1.0F;
        double inv = 0.0;
        if (max_abs > 0.0F && std::isfinite(max_abs)) {
            const double raw_scale_d = static_cast<double>(max_abs) / 127.0;
            const float raw_scale_f = static_cast<float>(raw_scale_d);
            scale = (std::isfinite(raw_scale_f) && raw_scale_f >= kMinNormalScale)
                ? raw_scale_f
                : kMinNormalScale;
            inv = 1.0 / static_cast<double>(scale);
        }
        q.row_scales[r] = scale;
        for (std::uint32_t c = 0U; c < src.cols; ++c) {
            const float v = src.fp32_data[row_off + c];
            if (inv == 0.0) {
                q.int8_data[row_off + c] = 0;
                continue;
            }
            const double scaled = std::round(static_cast<double>(v) * inv);
            const double clamped = std::clamp(scaled, -127.0, 127.0);
            q.int8_data[row_off + c] = static_cast<std::int8_t>(clamped);
        }
    }
    return q;
}

Result<std::vector<std::byte>> serialize_sxm(const SxmModel& model) {
    const std::uint32_t kind_raw = static_cast<std::uint32_t>(model.kind);
    if (kind_raw < 1U || kind_raw > 7U) {
        return Error{ErrorCode::invalid_argument, "unknown SXM model kind"};
    }
    if (model.num_features == 0U || model.num_classes == 0U || model.num_classes > kMaxClasses) {
        return Error{ErrorCode::invalid_argument, "invalid SXM model dimensions"};
    }
    if (model.tensors.size() > kMaxTensors) {
        return Error{ErrorCode::invalid_argument, "too many tensors in SXM model"};
    }
    for (const auto& t : model.tensors) {
        auto v = validate_tensor(t);
        if (!v) {
            return v.error();
        }
    }

    std::vector<std::byte> out;
    out.reserve(4096U);
    append_bytes(out, kSxmMagic.data(), 4U);
    append_u32_le(out, kSxmFormatVersion);
    append_u32_le(out, static_cast<std::uint32_t>(model.kind));
    append_u64_le(out, model.schema_hash);
    append_u32_le(out, model.num_features);
    append_u32_le(out, model.num_classes);
    append_u32_le(out, model.hidden_dim);
    append_u32_le(out, static_cast<std::uint32_t>(model.class_names.size()));
    for (const auto& cname : model.class_names) {
        if (cname.size() > kMaxNameLen) {
            return Error{ErrorCode::invalid_argument, "class name exceeds max length"};
        }
        append_u32_le(out, static_cast<std::uint32_t>(cname.size()));
        append_bytes(out, cname.data(), cname.size());
    }

    append_u32_le(out, static_cast<std::uint32_t>(model.tensors.size()));
    for (const auto& t : model.tensors) {
        append_u32_le(out, static_cast<std::uint32_t>(t.name.size()));
        append_bytes(out, t.name.data(), t.name.size());
        append_u8(out, static_cast<std::uint8_t>(t.dtype));
        append_u32_le(out, t.rows);
        append_u32_le(out, t.cols);
        if (t.dtype == SxmTensorDType::fp32) {
            const std::uint64_t byte_len = static_cast<std::uint64_t>(t.fp32_data.size()) * 4ULL;
            append_u64_le(out, byte_len);
            for (const float v : t.fp32_data) {
                append_f32_le(out, v);
            }
        } else {
            const std::uint64_t byte_len =
                static_cast<std::uint64_t>(t.row_scales.size()) * 4ULL +
                static_cast<std::uint64_t>(t.int8_data.size());
            append_u64_le(out, byte_len);
            for (const float sc : t.row_scales) {
                append_f32_le(out, sc);
            }
            append_bytes(out, t.int8_data.data(), t.int8_data.size());
        }
    }

    const Sha256Digest digest = sha256_bytes(out);
    append_bytes(out, digest.data(), digest.size());
    return out;
}

Result<SxmModel> deserialize_sxm(std::span<const std::byte> data) {
    if (data.size() < 4U + 32U || data.size() > kMaxSxmFileBytes) {
        return Error{ErrorCode::parse_error, "SXM buffer size out of bounds"};
    }
    const std::size_t payload_size = data.size() - 32U;
    const Sha256Digest calc = sha256_bytes(data.subspan(0U, payload_size));
    if (std::memcmp(calc.data(), data.data() + payload_size, 32U) != 0) {
        return Error{ErrorCode::parse_error, "SXM SHA-256 checksum mismatch"};
    }

    ByteReader r{data.subspan(0U, payload_size), 0U};
    if (!r.has(4U) || std::memcmp(data.data(), kSxmMagic.data(), 4U) != 0) {
        return Error{ErrorCode::parse_error, "invalid SXM magic header"};
    }
    r.pos += 4U;

    std::uint32_t version = 0U;
    std::uint32_t kind_raw = 0U;
    SxmModel model;
    if (!r.read_u32_le(version) || !r.read_u32_le(kind_raw) || !r.read_u64_le(model.schema_hash) ||
        !r.read_u32_le(model.num_features) || !r.read_u32_le(model.num_classes) ||
        !r.read_u32_le(model.hidden_dim)) {
        return Error{ErrorCode::parse_error, "truncated SXM header"};
    }
    if (version != kSxmFormatVersion) {
        return Error{ErrorCode::schema_mismatch, "unsupported SXM version"};
    }
    if (kind_raw < 1U || kind_raw > 7U) {
        return Error{ErrorCode::schema_mismatch, "unknown SXM model kind"};
    }
    model.kind = static_cast<SxmModelKind>(kind_raw);
    if (model.num_features == 0U || model.num_classes == 0U || model.num_classes > kMaxClasses) {
        return Error{ErrorCode::schema_mismatch, "invalid SXM model dimensions"};
    }

    std::uint32_t num_class_names = 0U;
    if (!r.read_u32_le(num_class_names) || num_class_names > kMaxClasses) {
        return Error{ErrorCode::parse_error, "invalid SXM class name count"};
    }
    model.class_names.resize(num_class_names);
    for (std::uint32_t i = 0U; i < num_class_names; ++i) {
        if (!r.read_string(model.class_names[i])) {
            return Error{ErrorCode::parse_error, "truncated SXM class name"};
        }
    }

    std::uint32_t num_tensors = 0U;
    if (!r.read_u32_le(num_tensors) || num_tensors > kMaxTensors) {
        return Error{ErrorCode::parse_error, "invalid SXM tensor count"};
    }
    model.tensors.reserve(num_tensors);
    for (std::uint32_t ti = 0U; ti < num_tensors; ++ti) {
        SxmTensor t;
        std::uint8_t dtype_raw = 0U;
        std::uint64_t byte_len = 0U;
        if (!r.read_string(t.name) || !r.read_u8(dtype_raw) || !r.read_u32_le(t.rows) ||
            !r.read_u32_le(t.cols) || !r.read_u64_le(byte_len)) {
            return Error{ErrorCode::parse_error, "truncated SXM tensor header"};
        }
        if (!r.has(static_cast<std::size_t>(byte_len))) {
            return Error{ErrorCode::parse_error, "SXM tensor payload out of bounds"};
        }
        const std::uint64_t elems = static_cast<std::uint64_t>(t.rows) * static_cast<std::uint64_t>(t.cols);
        if (elems == 0ULL || elems > (16ULL * 1024ULL * 1024ULL)) {
            return Error{ErrorCode::parse_error, "SXM tensor element count out of bounds"};
        }
        if (dtype_raw == static_cast<std::uint8_t>(SxmTensorDType::fp32)) {
            t.dtype = SxmTensorDType::fp32;
            if (byte_len != elems * 4ULL) {
                return Error{ErrorCode::parse_error, "SXM FP32 tensor byte length mismatch"};
            }
            t.fp32_data.resize(static_cast<std::size_t>(elems));
            for (std::size_t k = 0U; k < t.fp32_data.size(); ++k) {
                if (!r.read_f32_le(t.fp32_data[k])) {
                    return Error{ErrorCode::parse_error, "invalid FP32 value in SXM tensor"};
                }
            }
        } else if (dtype_raw == static_cast<std::uint8_t>(SxmTensorDType::int8_per_row)) {
            t.dtype = SxmTensorDType::int8_per_row;
            const std::uint64_t expected_bytes = static_cast<std::uint64_t>(t.rows) * 4ULL + elems;
            if (byte_len != expected_bytes) {
                return Error{ErrorCode::parse_error, "SXM INT8 tensor byte length mismatch"};
            }
            t.row_scales.resize(t.rows);
            for (std::uint32_t row = 0U; row < t.rows; ++row) {
                if (!r.read_f32_le(t.row_scales[row]) || t.row_scales[row] <= 0.0F) {
                    return Error{ErrorCode::parse_error, "invalid INT8 scale in SXM tensor"};
                }
            }
            t.int8_data.resize(static_cast<std::size_t>(elems));
            std::memcpy(t.int8_data.data(), data.data() + r.pos, static_cast<std::size_t>(elems));
            r.pos += static_cast<std::size_t>(elems);
        } else {
            return Error{ErrorCode::unsupported, "unsupported SXM tensor dtype"};
        }
        model.tensors.push_back(std::move(t));
    }

    if (r.pos != payload_size) {
        return Error{ErrorCode::parse_error, "trailing bytes in SXM payload"};
    }
    return model;
}

#if !defined(__wasm__)
Result<std::monostate> save_sxm_file(const std::filesystem::path& path, const SxmModel& model) {
    auto bytes_res = serialize_sxm(model);
    if (!bytes_res) {
        return bytes_res.error();
    }
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return Error{ErrorCode::io_error, "failed to open SXM output file: " + path.string()};
    }
    const auto& bytes = bytes_res.value();
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out.good()) {
        return Error{ErrorCode::io_error, "failed to write/flush SXM output file: " + path.string()};
    }
    out.close();
    if (!out.good()) {
        return Error{ErrorCode::io_error, "failed to close SXM output file: " + path.string()};
    }
    return std::monostate{};
}

Result<SxmModel> load_sxm_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Error{ErrorCode::io_error, "failed to open SXM file: " + path.string()};
    }
    const std::streamsize sz = in.tellg();
    if (sz <= 0 || static_cast<std::size_t>(sz) > kMaxSxmFileBytes) {
        return Error{ErrorCode::io_error, "SXM file size invalid: " + path.string()};
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::byte> buf(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(buf.data()), sz)) {
        return Error{ErrorCode::io_error, "failed to read SXM file: " + path.string()};
    }
    return deserialize_sxm(buf);
}
#endif

}

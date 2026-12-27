#pragma once

#include <cstddef>
#include <cstdint>

#include "sentinel/html/html_cherry_dom.hpp"
#include "sentinel/micro_ml/math_cherry_v6.hpp"

namespace sentinel::article {

inline constexpr std::uint32_t kCherryV6NumNodeFeatures = 64U;
inline constexpr std::uint32_t kCherryV6NumEdgeFeatures = 8U;
inline constexpr std::uint32_t kCherryV6NumDocMetaFeatures = 12U;
inline constexpr std::size_t kCherryV6MaxItems = 2048U;

[[nodiscard]] std::uint64_t math_cherry_v6_schema_hash() noexcept;
[[nodiscard]] micro_ml::MathCherryV6Dims default_math_cherry_v6_dims() noexcept;

struct BuiltMathCherryV6Inputs {
    micro_ml::MathCherryV6DocInput input{};
};

[[nodiscard]] BuiltMathCherryV6Inputs build_math_cherry_v6_inputs(
    const html::CherryDomDocument& doc,
    std::size_t max_items = kCherryV6MaxItems);

}

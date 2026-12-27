#pragma once

#include <cstdint>

namespace sentinel::detail {

struct CodepointRange {
    std::uint32_t first;
    std::uint32_t last;
};

struct CodepointPair {
    std::uint32_t key;
    std::uint32_t value;
};

struct CodepointTriple {
    std::uint32_t first;
    std::uint32_t second;
    std::uint32_t third;
};

}

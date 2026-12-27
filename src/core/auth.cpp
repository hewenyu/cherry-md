#include "sentinel/upstream/auth.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace sentinel {

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string_view trim_ascii(std::string_view s) noexcept {
    while (!s.empty() &&
           (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1U);
    }
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1U);
    }
    return s;
}

bool constant_time_equals(std::string_view candidate, std::string_view expected) noexcept {
    volatile unsigned int diff = (candidate.size() == expected.size()) ? 0U : 1U;
    const std::size_t cand_len = candidate.size();
    for (std::size_t i = 0U; i < expected.size(); ++i) {
        const unsigned char exp_b = static_cast<unsigned char>(expected[i]);
        const unsigned char cand_b =
            (i < cand_len) ? static_cast<unsigned char>(candidate[i]) : 0U;
        const unsigned int cur = diff;
        diff = cur | static_cast<unsigned int>(exp_b ^ cand_b);
    }
    return diff == 0U;
}

}

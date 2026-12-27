#pragma once

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

namespace sentinel::test {

template <typename T>
std::string format_value(const T& value) {
    std::ostringstream oss;
    if constexpr (std::is_enum_v<T>) {
        oss << static_cast<long long>(value);
    } else {
        oss << value;
    }
    return oss.str();
}

struct Context {
    int passed{0};
    int failed{0};
};

inline void fail(
    Context& ctx,
    std::string_view expr,
    const char* file,
    int line,
    std::string_view detail = {}) {
    ++ctx.failed;
    std::cerr << "[FAIL] " << file << ":" << line << " (" << expr << ")";
    if (!detail.empty()) {
        std::cerr << " - " << detail;
    }
    std::cerr << '\n';
}

inline void pass(Context& ctx) noexcept {
    ++ctx.passed;
}

inline int summarize(const Context& ctx, std::string_view suite) {
    std::cout << "[" << suite << "] passed=" << ctx.passed << " failed=" << ctx.failed << '\n';
    return ctx.failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

}

#define EXPECT_TRUE(ctx, cond)                                                               \
    do {                                                                                     \
        if (static_cast<bool>(cond)) {                                                       \
            sentinel::test::pass(ctx);                                                       \
        } else {                                                                             \
            sentinel::test::fail(ctx, #cond, __FILE__, __LINE__);                            \
        }                                                                                    \
    } while (false)

#define EXPECT_EQ(ctx, lhs, rhs)                                                             \
    do {                                                                                     \
        const auto lhs_val = (lhs);                                                          \
        const auto rhs_val = (rhs);                                                          \
        if (lhs_val == rhs_val) {                                                            \
            sentinel::test::pass(ctx);                                                       \
        } else {                                                                             \
            sentinel::test::fail(                                                            \
                ctx,                                                                         \
                #lhs " == " #rhs,                                                            \
                __FILE__,                                                                    \
                __LINE__,                                                                    \
                "got " + sentinel::test::format_value(lhs_val) + ", expected " +             \
                    sentinel::test::format_value(rhs_val));                                  \
        }                                                                                    \
    } while (false)

#define EXPECT_NEAR(ctx, lhs, rhs, eps)                                                      \
    do {                                                                                     \
        const double lhs_val = static_cast<double>(lhs);                                     \
        const double rhs_val = static_cast<double>(rhs);                                     \
        const double diff = std::fabs(lhs_val - rhs_val);                                    \
        if (diff <= static_cast<double>(eps)) {                                              \
            sentinel::test::pass(ctx);                                                       \
        } else {                                                                             \
            std::ostringstream oss;                                                          \
            oss << "got " << lhs_val << ", expected " << rhs_val << " (diff=" << diff << ")";\
            sentinel::test::fail(ctx, #lhs " ~= " #rhs, __FILE__, __LINE__, oss.str());      \
        }                                                                                    \
    } while (false)

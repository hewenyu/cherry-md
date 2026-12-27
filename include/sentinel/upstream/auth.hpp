#pragma once

#include <string>
#include <string_view>

namespace sentinel {

[[nodiscard]] std::string to_lower_ascii(std::string_view s);
[[nodiscard]] std::string_view trim_ascii(std::string_view s) noexcept;
[[nodiscard]] bool constant_time_equals(
    std::string_view candidate,
    std::string_view expected) noexcept;

}

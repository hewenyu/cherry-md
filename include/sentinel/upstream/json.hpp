#pragma once

#include <cstddef>
#include <cstdint>
#if !defined(__wasm__)
#include <filesystem>
#endif
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "sentinel/upstream/error.hpp"

namespace sentinel {

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;
    using Storage = std::variant<
        std::nullptr_t,
        bool,
        std::int64_t,
        double,
        std::string,
        Array,
        Object>;

    JsonValue() noexcept : storage_(nullptr) {}
    JsonValue(std::nullptr_t) noexcept : storage_(nullptr) {}
    explicit JsonValue(bool value) noexcept : storage_(value) {}
    explicit JsonValue(std::int64_t value) noexcept : storage_(value) {}
    explicit JsonValue(double value) noexcept : storage_(value) {}
    explicit JsonValue(std::string value) noexcept : storage_(std::move(value)) {}
    explicit JsonValue(Array value) noexcept : storage_(std::move(value)) {}
    explicit JsonValue(Object value) noexcept : storage_(std::move(value)) {}

    [[nodiscard]] bool is_null() const noexcept {
        return std::holds_alternative<std::nullptr_t>(storage_);
    }
    [[nodiscard]] bool is_bool() const noexcept {
        return std::holds_alternative<bool>(storage_);
    }
    [[nodiscard]] bool is_int() const noexcept {
        return std::holds_alternative<std::int64_t>(storage_);
    }
    [[nodiscard]] bool is_double() const noexcept {
        return std::holds_alternative<double>(storage_);
    }
    [[nodiscard]] bool is_number() const noexcept {
        return is_int() || is_double();
    }
    [[nodiscard]] bool is_string() const noexcept {
        return std::holds_alternative<std::string>(storage_);
    }
    [[nodiscard]] bool is_array() const noexcept {
        return std::holds_alternative<Array>(storage_);
    }
    [[nodiscard]] bool is_object() const noexcept {
        return std::holds_alternative<Object>(storage_);
    }

    [[nodiscard]] bool as_bool() const;
    [[nodiscard]] std::int64_t as_int() const;
    [[nodiscard]] double as_number() const;
    [[nodiscard]] const std::string& as_string() const;
    [[nodiscard]] const Array& as_array() const;
    [[nodiscard]] const Object& as_object() const;

    [[nodiscard]] bool contains(std::string_view key) const noexcept;
    [[nodiscard]] const JsonValue& at(std::string_view key) const;
    [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept;

private:
    Storage storage_;
};

[[nodiscard]] Result<JsonValue> parse_json(std::string_view input);
#if !defined(__wasm__)
[[nodiscard]] Result<JsonValue> parse_json_file(const std::filesystem::path& path);
#endif
[[nodiscard]] std::string json_escape_str(std::string_view s);
[[nodiscard]] std::string format_fixed(double v, int digits = 6);

}

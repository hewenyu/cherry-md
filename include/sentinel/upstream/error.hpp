#pragma once

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

namespace sentinel {

enum class ErrorCode : std::uint8_t {
    io_error,
    parse_error,
    schema_mismatch,
    invalid_argument,
    backend_unavailable,
    backend_runtime_error,
    unsupported,
};

class SentinelError : public std::runtime_error {
public:
    SentinelError(ErrorCode code, std::string message)
        : std::runtime_error(std::move(message)), code_(code) {}

    [[nodiscard]] ErrorCode code() const noexcept { return code_; }

private:
    ErrorCode code_;
};

struct Error {
    ErrorCode code{ErrorCode::invalid_argument};
    std::string message{};
};

template <typename T>
class Result {
public:
    Result(T value) : storage_(std::move(value)) {}
    template <typename... Args>
    explicit Result(std::in_place_t, Args&&... args)
        : storage_(std::in_place_type<T>, std::forward<Args>(args)...) {}
    Result(Error err) : storage_(std::move(err)) {}

    [[nodiscard]] bool has_value() const noexcept {
        return std::holds_alternative<T>(storage_);
    }

    explicit operator bool() const noexcept { return has_value(); }

    [[nodiscard]] const T& value() const& {
        if (!has_value()) {
#if defined(__cpp_exceptions)
            const auto& err = std::get<Error>(storage_);
            throw SentinelError(err.code, err.message);
#else
            std::abort();
#endif
        }
        return std::get<T>(storage_);
    }

    [[nodiscard]] T& value() & {
        if (!has_value()) {
#if defined(__cpp_exceptions)
            const auto& err = std::get<Error>(storage_);
            throw SentinelError(err.code, err.message);
#else
            std::abort();
#endif
        }
        return std::get<T>(storage_);
    }

    [[nodiscard]] T&& value() && {
        if (!has_value()) {
#if defined(__cpp_exceptions)
            const auto& err = std::get<Error>(storage_);
            throw SentinelError(err.code, err.message);
#else
            std::abort();
#endif
        }
        return std::get<T>(std::move(storage_));
    }

    [[nodiscard]] const Error& error() const& {
        return std::get<Error>(storage_);
    }

private:
    std::variant<T, Error> storage_;
};

}

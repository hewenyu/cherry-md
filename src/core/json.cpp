#include "sentinel/upstream/json.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#if !defined(__wasm__)
#include <fstream>
#endif
#include <iomanip>
#include <limits>
#include <sstream>

namespace sentinel {

namespace {

constexpr std::size_t kMaxJsonDepth = 256;

void append_utf8(std::string& out, std::uint32_t codepoint) {
    if (codepoint <= 0x7FU) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | ((codepoint >> 6U) & 0x1FU)));
        out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    } else if (codepoint <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | ((codepoint >> 12U) & 0x0FU)));
        out.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | ((codepoint >> 18U) & 0x07U)));
        out.push_back(static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    }
}

class JsonParser {
public:
    explicit JsonParser(std::string_view input) noexcept : input_(input) {}

    [[nodiscard]] Result<JsonValue> parse() {
        skip_ws();
        auto val = parse_value(0);
        if (!val) {
            return val.error();
        }
        skip_ws();
        if (pos_ != input_.size()) {
            return make_error("unexpected trailing characters");
        }
        return val;
    }

private:
    [[nodiscard]] Error make_error(std::string_view detail) const {
        return Error{
            ErrorCode::parse_error,
            "JSON parse error at byte " + std::to_string(pos_) + ": " + std::string(detail),
        };
    }

    void skip_ws() noexcept {
        while (pos_ < input_.size()) {
            const char ch = input_[pos_];
            if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    [[nodiscard]] Result<JsonValue> parse_value(std::size_t depth) {
        if (depth > kMaxJsonDepth) {
            return make_error("maximum nesting depth exceeded");
        }
        if (pos_ >= input_.size()) {
            return make_error("unexpected end of input");
        }
        const char ch = input_[pos_];
        switch (ch) {
            case 'n':
                return parse_null();
            case 't':
            case 'f':
                return parse_bool();
            case '"': {
                auto str = parse_string();
                if (!str) {
                    return str.error();
                }
                return JsonValue(std::move(str).value());
            }
            case '[':
                return parse_array(depth + 1);
            case '{':
                return parse_object(depth + 1);
            default:
                if (ch == '-' || (ch >= '0' && ch <= '9')) {
                    return parse_number();
                }
                return make_error("unexpected token");
        }
    }

    [[nodiscard]] Result<JsonValue> parse_null() {
        if (input_.substr(pos_, 4) != "null") {
            return make_error("invalid literal");
        }
        pos_ += 4;
        return JsonValue(nullptr);
    }

    [[nodiscard]] Result<JsonValue> parse_bool() {
        if (input_.substr(pos_, 4) == "true") {
            pos_ += 4;
            return JsonValue(true);
        }
        if (input_.substr(pos_, 5) == "false") {
            pos_ += 5;
            return JsonValue(false);
        }
        return make_error("invalid boolean literal");
    }

    [[nodiscard]] Result<std::uint16_t> parse_hex4() {
        if (pos_ + 4 > input_.size()) {
            return make_error("truncated unicode escape");
        }
        std::uint16_t value = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const char c = input_[pos_++];
            std::uint16_t digit = 0;
            if (c >= '0' && c <= '9') {
                digit = static_cast<std::uint16_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = static_cast<std::uint16_t>(10 + (c - 'a'));
            } else if (c >= 'A' && c <= 'F') {
                digit = static_cast<std::uint16_t>(10 + (c - 'A'));
            } else {
                return make_error("invalid hex digit in unicode escape");
            }
            value = static_cast<std::uint16_t>((value << 4U) | digit);
        }
        return value;
    }

    [[nodiscard]] static constexpr bool is_utf8_cont(std::uint8_t byte) noexcept {
        return byte >= 0x80U && byte <= 0xBFU;
    }

    [[nodiscard]] Result<std::monostate> consume_utf8_multibyte(
        std::uint8_t b0,
        std::string& out) {
        if (b0 >= 0xC2U && b0 <= 0xDFU) {
            if (input_.size() - pos_ < 1) {
                return make_error("truncated 2-byte UTF-8 sequence in string");
            }
            const auto b1 = static_cast<std::uint8_t>(input_[pos_]);
            if (!is_utf8_cont(b1)) {
                return make_error("invalid continuation byte in 2-byte UTF-8 sequence");
            }
            ++pos_;
            out.push_back(static_cast<char>(b0));
            out.push_back(static_cast<char>(b1));
            return std::monostate{};
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU) {
            if (input_.size() - pos_ < 2) {
                return make_error("truncated 3-byte UTF-8 sequence in string");
            }
            const auto b1 = static_cast<std::uint8_t>(input_[pos_]);
            const auto b2 = static_cast<std::uint8_t>(input_[pos_ + 1]);
            const std::uint8_t b1_min = (b0 == 0xE0U) ? 0xA0U : 0x80U;
            const std::uint8_t b1_max = (b0 == 0xEDU) ? 0x9FU : 0xBFU;
            if (b1 < b1_min || b1 > b1_max || !is_utf8_cont(b2)) {
                return make_error("invalid 3-byte UTF-8 sequence in string");
            }
            pos_ += 2;
            out.push_back(static_cast<char>(b0));
            out.push_back(static_cast<char>(b1));
            out.push_back(static_cast<char>(b2));
            return std::monostate{};
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U) {
            if (input_.size() - pos_ < 3) {
                return make_error("truncated 4-byte UTF-8 sequence in string");
            }
            const auto b1 = static_cast<std::uint8_t>(input_[pos_]);
            const auto b2 = static_cast<std::uint8_t>(input_[pos_ + 1]);
            const auto b3 = static_cast<std::uint8_t>(input_[pos_ + 2]);
            const std::uint8_t b1_min = (b0 == 0xF0U) ? 0x90U : 0x80U;
            const std::uint8_t b1_max = (b0 == 0xF4U) ? 0x8FU : 0xBFU;
            if (b1 < b1_min || b1 > b1_max || !is_utf8_cont(b2) || !is_utf8_cont(b3)) {
                return make_error("invalid 4-byte UTF-8 sequence in string");
            }
            pos_ += 3;
            out.push_back(static_cast<char>(b0));
            out.push_back(static_cast<char>(b1));
            out.push_back(static_cast<char>(b2));
            out.push_back(static_cast<char>(b3));
            return std::monostate{};
        }
        return make_error("invalid UTF-8 lead byte in string");
    }

    [[nodiscard]] Result<std::string> parse_string() {
        if (pos_ >= input_.size() || input_[pos_] != '"') {
            return make_error("expected '\"'");
        }
        ++pos_;
        std::string out;
        while (pos_ < input_.size()) {
            const char ch = input_[pos_++];
            if (ch == '"') {
                return out;
            }
            const auto b0 = static_cast<std::uint8_t>(ch);
            if (b0 < 0x20U) {
                return make_error("unescaped control character in string");
            }
            if (b0 >= 0x80U) {
                auto utf8_res = consume_utf8_multibyte(b0, out);
                if (!utf8_res) {
                    return utf8_res.error();
                }
                continue;
            }
            if (ch != '\\') {
                out.push_back(ch);
                continue;
            }
            if (pos_ >= input_.size()) {
                return make_error("unterminated escape sequence");
            }
            const char esc = input_[pos_++];
            switch (esc) {
                case '"':
                    out.push_back('"');
                    break;
                case '\\':
                    out.push_back('\\');
                    break;
                case '/':
                    out.push_back('/');
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    auto unit = parse_hex4();
                    if (!unit) {
                        return unit.error();
                    }
                    const std::uint16_t hi = unit.value();
                    if (hi >= 0xD800U && hi <= 0xDBFFU) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') {
                            return make_error("missing low surrogate in unicode escape");
                        }
                        pos_ += 2;
                        auto low = parse_hex4();
                        if (!low) {
                            return low.error();
                        }
                        const std::uint16_t lo = low.value();
                        if (lo < 0xDC00U || lo > 0xDFFFU) {
                            return make_error("invalid low surrogate in unicode escape");
                        }
                        const std::uint32_t cp =
                            0x10000U + ((static_cast<std::uint32_t>(hi - 0xD800U) << 10U) |
                                        static_cast<std::uint32_t>(lo - 0xDC00U));
                        append_utf8(out, cp);
                    } else if (hi >= 0xDC00U && hi <= 0xDFFFU) {
                        return make_error("unexpected low surrogate in unicode escape");
                    } else {
                        append_utf8(out, hi);
                    }
                    break;
                }
                default:
                    return make_error("invalid escape sequence");
            }
        }
        return make_error("unterminated string");
    }

    [[nodiscard]] Result<JsonValue> parse_number() {
        const std::size_t start = pos_;
        if (input_[pos_] == '-') {
            ++pos_;
            if (pos_ >= input_.size()) {
                return make_error("incomplete negative number");
            }
        }
        if (input_[pos_] == '0') {
            ++pos_;
        } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        } else {
            return make_error("invalid number format");
        }

        bool is_float = false;
        if (pos_ < input_.size() && input_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                return make_error("missing digits after decimal point");
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                return make_error("missing digits in exponent");
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }

        const std::string_view token = input_.substr(start, pos_ - start);
        if (!is_float) {
            std::int64_t int_val = 0;
            const auto* begin = token.data();
            const auto* end = token.data() + token.size();
            const auto [ptr, ec] = std::from_chars(begin, end, int_val);
            if (ec == std::errc{} && ptr == end) {
                return JsonValue(int_val);
            }
        }

        const std::string copy(token);
        char* end_ptr = nullptr;
        const double dbl_val = std::strtod(copy.c_str(), &end_ptr);
        if (end_ptr != copy.c_str() + copy.size() || !std::isfinite(dbl_val)) {
            return make_error("number out of range or non-finite");
        }
        return JsonValue(dbl_val);
    }

    [[nodiscard]] Result<JsonValue> parse_array(std::size_t depth) {
        ++pos_;
        JsonValue::Array items;
        skip_ws();
        if (pos_ < input_.size() && input_[pos_] == ']') {
            ++pos_;
            return Result<JsonValue>(std::in_place, std::move(items));
        }
        while (true) {
            skip_ws();
            auto elem = parse_value(depth);
            if (!elem) {
                return elem.error();
            }
            items.push_back(std::move(elem).value());
            skip_ws();
            if (pos_ >= input_.size()) {
                return make_error("unterminated array");
            }
            if (input_[pos_] == ']') {
                ++pos_;
                return Result<JsonValue>(std::in_place, std::move(items));
            }
            if (input_[pos_] != ',') {
                return make_error("expected ',' or ']' in array");
            }
            ++pos_;
        }
    }

    [[nodiscard]] Result<JsonValue> parse_object(std::size_t depth) {
        ++pos_;
        JsonValue::Object fields;
        skip_ws();
        if (pos_ < input_.size() && input_[pos_] == '}') {
            ++pos_;
            return Result<JsonValue>(std::in_place, std::move(fields));
        }
        while (true) {
            skip_ws();
            auto key = parse_string();
            if (!key) {
                return key.error();
            }
            skip_ws();
            if (pos_ >= input_.size() || input_[pos_] != ':') {
                return make_error("expected ':' after object key");
            }
            ++pos_;
            skip_ws();
            auto val = parse_value(depth);
            if (!val) {
                return val.error();
            }
            fields.insert_or_assign(std::move(key).value(), std::move(val).value());
            skip_ws();
            if (pos_ >= input_.size()) {
                return make_error("unterminated object");
            }
            if (input_[pos_] == '}') {
                ++pos_;
                return Result<JsonValue>(std::in_place, std::move(fields));
            }
            if (input_[pos_] != ',') {
                return make_error("expected ',' or '}' in object");
            }
            ++pos_;
        }
    }

    std::string_view input_;
    std::size_t pos_{0};
};

}

bool JsonValue::as_bool() const {
    if (!is_bool()) {
#if defined(__cpp_exceptions)
        throw SentinelError(ErrorCode::parse_error, "JSON value is not a boolean");
#else
        std::abort();
#endif
    }
    return std::get<bool>(storage_);
}

std::int64_t JsonValue::as_int() const {
    if (!is_int()) {
#if defined(__cpp_exceptions)
        throw SentinelError(ErrorCode::parse_error, "JSON value is not an integer");
#else
        std::abort();
#endif
    }
    return std::get<std::int64_t>(storage_);
}

double JsonValue::as_number() const {
    if (is_int()) {
        return static_cast<double>(std::get<std::int64_t>(storage_));
    }
    if (is_double()) {
        return std::get<double>(storage_);
    }
#if defined(__cpp_exceptions)
    throw SentinelError(ErrorCode::parse_error, "JSON value is not a number");
#else
    std::abort();
#endif
}

const std::string& JsonValue::as_string() const {
    if (!is_string()) {
#if defined(__cpp_exceptions)
        throw SentinelError(ErrorCode::parse_error, "JSON value is not a string");
#else
        std::abort();
#endif
    }
    return std::get<std::string>(storage_);
}

const JsonValue::Array& JsonValue::as_array() const {
    if (!is_array()) {
#if defined(__cpp_exceptions)
        throw SentinelError(ErrorCode::parse_error, "JSON value is not an array");
#else
        std::abort();
#endif
    }
    return std::get<Array>(storage_);
}

const JsonValue::Object& JsonValue::as_object() const {
    if (!is_object()) {
#if defined(__cpp_exceptions)
        throw SentinelError(ErrorCode::parse_error, "JSON value is not an object");
#else
        std::abort();
#endif
    }
    return std::get<Object>(storage_);
}

bool JsonValue::contains(std::string_view key) const noexcept {
    return find(key) != nullptr;
}

const JsonValue& JsonValue::at(std::string_view key) const {
    const auto* value = find(key);
    if (value == nullptr) {
#if defined(__cpp_exceptions)
        throw SentinelError(
            ErrorCode::parse_error,
            "missing required JSON key: " + std::string(key));
#else
        std::abort();
#endif
    }
    return *value;
}

const JsonValue* JsonValue::find(std::string_view key) const noexcept {
    if (!is_object()) {
        return nullptr;
    }
    const auto& obj = std::get<Object>(storage_);
    const auto it = obj.find(key);
    if (it == obj.end()) {
        return nullptr;
    }
    return &it->second;
}

Result<JsonValue> parse_json(std::string_view input) {
    JsonParser parser(input);
    return parser.parse();
}

#if !defined(__wasm__)
Result<JsonValue> parse_json_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return Error{ErrorCode::io_error, "failed to open JSON file: " + path.string()};
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (!file && !file.eof()) {
        return Error{ErrorCode::io_error, "failed to read JSON file: " + path.string()};
    }
    return parse_json(buffer.str());
}
#endif

std::string json_escape_str(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2U);
    out.push_back('"');
    for (const unsigned char ch : s) {
        switch (ch) {
            case '"':
                out.append("\\\"");
                break;
            case '\\':
                out.append("\\\\");
                break;
            case '\b':
                out.append("\\b");
                break;
            case '\f':
                out.append("\\f");
                break;
            case '\n':
                out.append("\\n");
                break;
            case '\r':
                out.append("\\r");
                break;
            case '\t':
                out.append("\\t");
                break;
            default:
                if (ch < 0x20U) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out.append("\\u00");
                    out.push_back(kHex[(ch >> 4U) & 0xFU]);
                    out.push_back(kHex[ch & 0xFU]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string format_fixed(double v, int digits) {
    if (!std::isfinite(v)) {
        return "0.0";
    }
    const double scale = std::pow(10.0, static_cast<double>(digits));
    double rounded = std::round(v * scale) / scale;
    if (rounded == 0.0) {
        rounded = 0.0;
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(digits) << rounded;
    return oss.str();
}

}

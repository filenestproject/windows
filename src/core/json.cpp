#include "core/json.hpp"

#include "core/error.hpp"
#include "core/utf8.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace filenest::json {
namespace {

class Parser final {
public:
    explicit Parser(const std::string_view input) : input_(input) {}

    Value ParseDocument() {
        SkipWhitespace();
        auto value = ParseValue();
        SkipWhitespace();
        if (position_ != input_.size()) {
            Fail("Unexpected trailing JSON data");
        }
        return value;
    }

private:
    [[noreturn]] void Fail(const std::string_view reason) const {
        throw Error(ErrorCode::invalid_response,
                    std::string(reason) + " at JSON byte " + std::to_string(position_));
    }

    void SkipWhitespace() {
        while (position_ < input_.size()) {
            const char value = input_[position_];
            if (value != ' ' && value != '\t' && value != '\r' && value != '\n') {
                break;
            }
            ++position_;
        }
    }

    bool Consume(const char expected) {
        if (position_ < input_.size() && input_[position_] == expected) {
            ++position_;
            return true;
        }
        return false;
    }

    Value ParseValue() {
        if (position_ >= input_.size()) {
            Fail("Expected a JSON value");
        }
        switch (input_[position_]) {
        case 'n':
            ParseLiteral("null");
            return Value(nullptr);
        case 't':
            ParseLiteral("true");
            return Value(true);
        case 'f':
            ParseLiteral("false");
            return Value(false);
        case '"':
            return Value(ParseString());
        case '[':
            return Value(ParseArray());
        case '{':
            return Value(ParseObject());
        default:
            if (input_[position_] == '-' || (input_[position_] >= '0' && input_[position_] <= '9')) {
                return ParseNumber();
            }
            Fail("Expected a JSON value");
        }
    }

    void ParseLiteral(const std::string_view literal) {
        if (input_.substr(position_, literal.size()) != literal) {
            Fail("Invalid JSON literal");
        }
        position_ += literal.size();
    }

    std::uint32_t ParseHexQuad() {
        if (position_ + 4 > input_.size()) {
            Fail("Incomplete JSON Unicode escape");
        }
        std::uint32_t value = 0;
        for (int count = 0; count < 4; ++count) {
            const char digit = input_[position_++];
            value <<= 4U;
            if (digit >= '0' && digit <= '9') {
                value |= static_cast<std::uint32_t>(digit - '0');
            } else if (digit >= 'a' && digit <= 'f') {
                value |= static_cast<std::uint32_t>(digit - 'a' + 10);
            } else if (digit >= 'A' && digit <= 'F') {
                value |= static_cast<std::uint32_t>(digit - 'A' + 10);
            } else {
                Fail("Invalid JSON Unicode escape");
            }
        }
        return value;
    }

    std::string ParseString() {
        if (!Consume('"')) {
            Fail("Expected JSON string");
        }
        std::string output;
        while (position_ < input_.size()) {
            const auto byte = static_cast<unsigned char>(input_[position_++]);
            if (byte == '"') {
                static_cast<void>(DecodeUtf8(output));
                return output;
            }
            if (byte < 0x20U) {
                Fail("Unescaped control character in JSON string");
            }
            if (byte != '\\') {
                output.push_back(static_cast<char>(byte));
                continue;
            }
            if (position_ >= input_.size()) {
                Fail("Incomplete JSON escape");
            }
            const char escape = input_[position_++];
            switch (escape) {
            case '"': output.push_back('"'); break;
            case '\\': output.push_back('\\'); break;
            case '/': output.push_back('/'); break;
            case 'b': output.push_back('\b'); break;
            case 'f': output.push_back('\f'); break;
            case 'n': output.push_back('\n'); break;
            case 'r': output.push_back('\r'); break;
            case 't': output.push_back('\t'); break;
            case 'u': {
                std::uint32_t code_point = ParseHexQuad();
                if (code_point >= 0xd800U && code_point <= 0xdbffU) {
                    if (position_ + 2 > input_.size() || input_[position_] != '\\' ||
                        input_[position_ + 1] != 'u') {
                        Fail("Missing low surrogate in JSON string");
                    }
                    position_ += 2;
                    const std::uint32_t low = ParseHexQuad();
                    if (low < 0xdc00U || low > 0xdfffU) {
                        Fail("Invalid low surrogate in JSON string");
                    }
                    code_point = 0x10000U + ((code_point - 0xd800U) << 10U) + (low - 0xdc00U);
                } else if (code_point >= 0xdc00U && code_point <= 0xdfffU) {
                    Fail("Unexpected low surrogate in JSON string");
                }
                output += EncodeUtf8(code_point);
                break;
            }
            default:
                Fail("Invalid JSON escape");
            }
        }
        Fail("Unterminated JSON string");
    }

    Value::Array ParseArray() {
        Consume('[');
        SkipWhitespace();
        Value::Array output;
        if (Consume(']')) {
            return output;
        }
        while (true) {
            SkipWhitespace();
            output.push_back(ParseValue());
            SkipWhitespace();
            if (Consume(']')) {
                return output;
            }
            if (!Consume(',')) {
                Fail("Expected ',' or ']' in JSON array");
            }
        }
    }

    Value::Object ParseObject() {
        Consume('{');
        SkipWhitespace();
        Value::Object output;
        if (Consume('}')) {
            return output;
        }
        while (true) {
            SkipWhitespace();
            auto key = ParseString();
            SkipWhitespace();
            if (!Consume(':')) {
                Fail("Expected ':' in JSON object");
            }
            SkipWhitespace();
            auto [iterator, inserted] = output.emplace(std::move(key), ParseValue());
            if (!inserted) {
                Fail("Duplicate key in JSON object");
            }
            SkipWhitespace();
            if (Consume('}')) {
                return output;
            }
            if (!Consume(',')) {
                Fail("Expected ',' or '}' in JSON object");
            }
        }
    }

    Value ParseNumber() {
        const std::size_t start = position_;
        Consume('-');
        if (Consume('0')) {
            if (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') {
                Fail("Leading zero in JSON number");
            }
        } else {
            const std::size_t digits = position_;
            while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') {
                ++position_;
            }
            if (digits == position_) {
                Fail("Invalid JSON number");
            }
        }

        bool integer = true;
        if (Consume('.')) {
            integer = false;
            const std::size_t digits = position_;
            while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') {
                ++position_;
            }
            if (digits == position_) {
                Fail("Invalid JSON fraction");
            }
        }
        if (position_ < input_.size() && (input_[position_] == 'e' || input_[position_] == 'E')) {
            integer = false;
            ++position_;
            if (position_ < input_.size() && (input_[position_] == '+' || input_[position_] == '-')) {
                ++position_;
            }
            const std::size_t digits = position_;
            while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') {
                ++position_;
            }
            if (digits == position_) {
                Fail("Invalid JSON exponent");
            }
        }

        const auto token = input_.substr(start, position_ - start);
        if (integer) {
            std::int64_t value = 0;
            const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
            if (result.ec == std::errc{} && result.ptr == token.data() + token.size()) {
                return Value(value);
            }
            Fail("JSON integer is outside the signed 64-bit range");
        }

        std::string copy(token);
        char* end = nullptr;
        const double value = std::strtod(copy.c_str(), &end);
        if (end != copy.c_str() + copy.size() || !std::isfinite(value)) {
            Fail("Invalid JSON floating-point number");
        }
        return Value(value);
    }

    std::string_view input_;
    std::size_t position_ = 0;
};

template <typename T>
const T& Get(const Value::Storage& storage, const std::string_view expected) {
    if (const auto* result = std::get_if<T>(&storage)) {
        return *result;
    }
    throw Error(ErrorCode::invalid_response, "Expected JSON " + std::string(expected));
}

} // namespace

Value::Value(Storage storage) : storage_(std::move(storage)) {}
bool Value::IsNull() const noexcept { return std::holds_alternative<std::nullptr_t>(storage_); }
bool Value::IsBool() const noexcept { return std::holds_alternative<bool>(storage_); }
bool Value::IsInteger() const noexcept { return std::holds_alternative<std::int64_t>(storage_); }
const bool& Value::AsBool() const { return Get<bool>(storage_, "boolean"); }
const std::int64_t& Value::AsInteger() const { return Get<std::int64_t>(storage_, "integer"); }
const std::string& Value::AsString() const { return Get<std::string>(storage_, "string"); }
const Value::Array& Value::AsArray() const { return Get<Array>(storage_, "array"); }
const Value::Object& Value::AsObject() const { return Get<Object>(storage_, "object"); }

Value Parse(const std::string_view input) {
    return Parser(input).ParseDocument();
}

const Value& Require(const Value::Object& object, const std::string_view key) {
    const auto iterator = object.find(key);
    if (iterator == object.end()) {
        throw Error(ErrorCode::invalid_response, "Missing JSON field '" + std::string(key) + "'");
    }
    return iterator->second;
}

} // namespace filenest::json

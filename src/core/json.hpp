#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace filenest::json {

class Value final {
public:
    using Array = std::vector<Value>;
    using Object = std::map<std::string, Value, std::less<>>;
    using Storage = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Array, Object>;

    explicit Value(Storage storage);

    [[nodiscard]] bool IsNull() const noexcept;
    [[nodiscard]] bool IsBool() const noexcept;
    [[nodiscard]] bool IsInteger() const noexcept;
    [[nodiscard]] const bool& AsBool() const;
    [[nodiscard]] const std::int64_t& AsInteger() const;
    [[nodiscard]] const std::string& AsString() const;
    [[nodiscard]] const Array& AsArray() const;
    [[nodiscard]] const Object& AsObject() const;

private:
    Storage storage_;
};

[[nodiscard]] Value Parse(std::string_view input);
[[nodiscard]] const Value& Require(const Value::Object& object, std::string_view key);

} // namespace filenest::json

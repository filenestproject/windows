#pragma once

#include <string>
#include <string_view>

namespace filenest {

class ApiUrl final {
public:
    explicit ApiUrl(std::string server_url);

    [[nodiscard]] const std::string& server_url() const noexcept;
    [[nodiscard]] std::string ServerInfo() const;
    [[nodiscard]] std::string ListChildren(std::string_view parent_id) const;
    [[nodiscard]] std::string Item(std::string_view id) const;
    [[nodiscard]] std::string Content(std::string_view id) const;

    [[nodiscard]] static std::string PercentEncode(std::string_view value);

private:
    std::string server_url_;
};

} // namespace filenest

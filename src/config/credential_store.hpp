#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace filenest {

class CredentialStore final {
public:
    static void SaveToken(std::string_view token);
    [[nodiscard]] static std::optional<std::string> LoadToken();
    static void DeleteToken();
};

} // namespace filenest

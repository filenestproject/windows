#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace filenest {

using HttpHeaders = std::vector<std::pair<std::string, std::string>>;
using BodySink = std::function<void(std::span<const std::byte>)>;

struct HttpResponse final {
    int status = 0;
    std::map<std::string, std::string, std::less<>> headers;
    std::string body;
};

using ResponseValidator = std::function<void(const HttpResponse&)>;

class IHttpTransport {
public:
    virtual ~IHttpTransport() = default;

    [[nodiscard]] virtual HttpResponse Get(std::string_view url, const HttpHeaders& headers) = 0;
    [[nodiscard]] virtual HttpResponse GetStreaming(std::string_view url,
                                                    const HttpHeaders& headers,
                                                    std::span<const int> accepted_statuses,
                                                    const ResponseValidator& validate_response,
                                                    const BodySink& sink,
                                                    std::stop_token stop_token) = 0;
};

[[nodiscard]] bool IsAcceptedStatus(int status, std::span<const int> accepted_statuses) noexcept;

} // namespace filenest

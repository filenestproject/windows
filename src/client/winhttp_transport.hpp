#pragma once

#include "client/http_transport.hpp"

#include <memory>

namespace filenest {

class WinHttpTransport final : public IHttpTransport {
public:
    WinHttpTransport();
    ~WinHttpTransport() override;
    WinHttpTransport(const WinHttpTransport&) = delete;
    WinHttpTransport& operator=(const WinHttpTransport&) = delete;

    [[nodiscard]] HttpResponse Get(std::string_view url, const HttpHeaders& headers) override;
    [[nodiscard]] HttpResponse GetStreaming(std::string_view url,
                                            const HttpHeaders& headers,
                                            std::span<const int> accepted_statuses,
                                            const ResponseValidator& validate_response,
                                            const BodySink& sink,
                                            std::stop_token stop_token) override;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace filenest

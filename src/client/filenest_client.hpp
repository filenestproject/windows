#pragma once

#include "cfapi/range.hpp"
#include "client/http_transport.hpp"
#include "client/url.hpp"
#include "model/remote_item.hpp"

#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace filenest {

class FileNestClient final {
public:
    FileNestClient(std::unique_ptr<IHttpTransport> transport, std::string server_url, std::string bearer_token);

    [[nodiscard]] ServerInfo GetServerInfo();
    [[nodiscard]] std::vector<RemoteItem> ListChildren(std::string_view parent_id);
    [[nodiscard]] RemoteItem GetItem(std::string_view id);

    void DownloadContent(std::string_view id,
                         ByteRange range,
                         const BodySink& sink,
                         std::stop_token stop_token);

private:
    [[nodiscard]] HttpHeaders AuthorizationHeaders() const;
    [[nodiscard]] HttpResponse GetAuthenticated(std::string_view url);
    void ThrowForResponse(const HttpResponse& response, std::string_view operation) const;

    std::unique_ptr<IHttpTransport> transport_;
    ApiUrl urls_;
    std::string bearer_token_;
};

} // namespace filenest

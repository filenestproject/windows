#include "cfapi/filename.hpp"
#include "cfapi/placeholder_identity.hpp"
#include "cfapi/range.hpp"
#include "client/filenest_client.hpp"
#include "client/url.hpp"
#include "config/config.hpp"
#include "core/error.hpp"
#include "core/json.hpp"
#include "model/protocol.hpp"

#include <array>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using Test = std::pair<std::string, std::function<void()>>;

[[noreturn]] void Fail(const std::string& message) {
    throw std::runtime_error(message);
}

void Check(const bool condition, const std::string& message) {
    if (!condition) {
        Fail(message);
    }
}

template <typename Callable>
void CheckError(const filenest::ErrorCode code, Callable&& callable) {
    try {
        callable();
    } catch (const filenest::Error& error) {
        Check(error.code() == code, "wrong FileNest error category");
        return;
    }
    Fail("expected a FileNest error");
}

class FakeTransport final : public filenest::IHttpTransport {
public:
    filenest::HttpResponse response;
    std::string last_url;
    filenest::HttpHeaders last_headers;
    std::vector<std::byte> stream_bytes;

    filenest::HttpResponse Get(const std::string_view url, const filenest::HttpHeaders& headers) override {
        last_url = url;
        last_headers = headers;
        return response;
    }

    filenest::HttpResponse GetStreaming(const std::string_view url,
                                        const filenest::HttpHeaders& headers,
                                        const std::span<const int> accepted,
                                        const filenest::ResponseValidator& validate_response,
                                        const filenest::BodySink& sink,
                                        const std::stop_token stop_token) override {
        last_url = url;
        last_headers = headers;
        if (stop_token.stop_requested()) {
            throw filenest::Error(filenest::ErrorCode::cancelled, "cancelled");
        }
        if (filenest::IsAcceptedStatus(response.status, accepted)) {
            validate_response(response);
            sink(stream_bytes);
        }
        return response;
    }
};

std::unique_ptr<FakeTransport> MakeFake(FakeTransport** output) {
    auto fake = std::make_unique<FakeTransport>();
    *output = fake.get();
    return fake;
}

} // namespace

int main() {
    using namespace filenest;
    const std::vector<Test> tests{
        {"server info parsing ignores unknown fields", [] {
             const auto info = ParseServerInfo(R"({
                "name":"FileNest","protocol_version":1,"extra":{"future":true},
                "capabilities":{"read":true,"write":false,"changes":false,"range_requests":true,"new":1}
             })");
             Check(info.name == "FileNest", "server name");
             Check(info.protocol_version == 1, "protocol version");
             Check(info.capabilities.read && info.capabilities.range_requests, "server capabilities");
             Check(!info.capabilities.write && !info.capabilities.changes, "read-only capabilities");
         }},
        {"item parsing maps fields", [] {
             const auto items = ParseItemList(R"({"items":[{
                "id":"opaque/id","parent_id":"root","name":"cat.jpg","type":"file",
                "size":481923,"modified_at":"2026-08-17T12:00:00.1234567Z","revision":"r1",
                "content_hash":"sha256:x","ignored":true
             },{
                "id":"folder","parent_id":"root","name":"Photos","type":"folder",
                "size":0,"modified_at":"2024-02-29T00:00:00Z","revision":"r2"
             }]})");
             Check(items.size() == 2, "item count");
             Check(items[0].type == RemoteItemType::file && items[0].size == 481923, "file mapping");
             Check(items[0].content_hash == "sha256:x", "optional content hash");
             Check(items[1].type == RemoteItemType::folder, "folder mapping");
         }},
        {"item parsing rejects malformed metadata", [] {
             CheckError(ErrorCode::invalid_response, [] {
                 static_cast<void>(ParseRemoteItem(R"({"id":"x","parent_id":"root","name":"x","type":"folder","size":1,"modified_at":"2026-08-17T12:00:00Z","revision":"r"})"));
             });
             CheckError(ErrorCode::invalid_response, [] {
                 static_cast<void>(ParseRfc3339Ticks("2023-02-29T00:00:00Z"));
             });
         }},
        {"RFC 3339 conversion preserves epoch and 100ns precision", [] {
             Check(ParseRfc3339Ticks("1970-01-01T00:00:00Z") == 0, "Unix epoch conversion");
             Check(ParseRfc3339Ticks("1970-01-01T00:00:00.1234567Z") == 1'234'567,
                   "fractional tick conversion");
             Check(ParseRfc3339Ticks("1601-01-01T00:00:00Z") == -11644473600LL * 10'000'000LL,
                   "FILETIME epoch conversion");
         }},
        {"JSON handles Unicode surrogate pairs", [] {
             const auto value = json::Parse(R"({"value":"cat \uD83D\uDC08"})");
             Check(json::Require(value.AsObject(), "value").AsString() == "cat \xF0\x9F\x90\x88", "Unicode decode");
             CheckError(ErrorCode::invalid_response, [] { static_cast<void>(json::Parse(R"("\uD800")")); });
         }},
        {"URLs preserve opaque IDs using percent encoding", [] {
             const ApiUrl urls("https://files.example:8443/");
             Check(urls.server_url() == "https://files.example:8443", "normalised URL");
             Check(urls.ListChildren("root/a+b") ==
                       "https://files.example:8443/api/v1/items?parent_id=root%2Fa%2Bb",
                   "parent URL");
             Check(urls.Content("opaque/id ?") ==
                       "https://files.example:8443/api/v1/items/opaque%2Fid%20%3F/content",
                   "content URL");
             CheckError(ErrorCode::invalid_configuration,
                        [] { static_cast<void>(ApiUrl("https://user@example.test/path")); });
             CheckError(ErrorCode::invalid_configuration,
                        [] { static_cast<void>(ApiUrl("https://example.test\n.invalid")); });
         }},
        {"placeholder identity round trips arbitrary UTF-8", [] {
             const std::string id = "opaque/\xE7\x8C\xAB";
             const auto encoded = EncodePlaceholderIdentity(id);
             Check(DecodePlaceholderIdentity(encoded) == id, "identity round trip");
             auto malformed = encoded;
             malformed[4] = std::byte{2};
             CheckError(ErrorCode::invalid_response,
                        [&] { static_cast<void>(DecodePlaceholderIdentity(malformed)); });
         }},
        {"range alignment is safe and EOF aware", [] {
             const auto middle = AlignHydrationRange(5000, 100, 10000);
             Check(middle.offset == 4096 && middle.length == 4096, "middle alignment");
             const auto end = AlignHydrationRange(9000, 1000, 10000);
             Check(end.offset == 8192 && end.length == 1808, "EOF alignment exception");
             const auto clamped = AlignHydrationRange(8192, 999999, 10000);
             Check(clamped.offset == 8192 && clamped.length == 1808, "range clamp");
         }},
        {"Windows filename validation rejects unsafe names", [] {
             Check(IsSupportedWindowsFilename("cat.jpg"), "ordinary name");
             Check(IsSupportedWindowsFilename("\xE7\x8C\xAB.jpg"), "Unicode name");
             for (const std::string_view value : {"", "..", "CON", "com1.txt", "COM\xC2\xB9.txt", "bad?.txt", "trail. "}) {
                 Check(!IsSupportedWindowsFilename(value), "unsafe name accepted: " + std::string(value));
             }
         }},
        {"configuration never serializes a token", [] {
#ifdef _WIN32
             const Config config{"http://127.0.0.1:8080", std::filesystem::path(L"C:\\Temp\\FileNest")};
#else
             const Config config{"http://127.0.0.1:8080", std::filesystem::path("/tmp/FileNest")};
#endif
             const auto text = SerializeConfig(config);
             Check(text.find("bearer_token=") == std::string::npos && text.find("secret") == std::string::npos,
                   "config serialized a credential");
             const auto parsed = ParseConfig(text);
             Check(parsed.server_url == config.server_url && parsed.sync_root == config.sync_root, "config round trip");
         }},
        {"client maps authentication errors", [] {
             FakeTransport* transport = nullptr;
             auto fake = MakeFake(&transport);
             transport->response.status = 401;
             FileNestClient client(std::move(fake), "http://localhost:8080", "secret");
             CheckError(ErrorCode::authentication_failed, [&] { static_cast<void>(client.GetServerInfo()); });
         }},
        {"client streams exact byte ranges", [] {
             FakeTransport* transport = nullptr;
             auto fake = MakeFake(&transport);
             transport->response.status = 206;
             transport->response.headers.emplace("content-range", "bytes 4096-4098/10000");
             transport->stream_bytes = {std::byte{1}, std::byte{2}, std::byte{3}};
             FileNestClient client(std::move(fake), "http://localhost:8080", "secret");
             std::vector<std::byte> result;
             client.DownloadContent("opaque/id", {4096, 3},
                                    [&](const std::span<const std::byte> bytes) {
                                        result.insert(result.end(), bytes.begin(), bytes.end());
                                    }, {});
             Check(result.size() == 3, "stream size");
             Check(transport->last_url.ends_with("/opaque%2Fid/content"), "stream URL");
             Check(transport->last_headers.back().second == "bytes=4096-4098", "Range header");
         }},
        {"client rejects a mismatched content range before streaming", [] {
             FakeTransport* transport = nullptr;
             auto fake = MakeFake(&transport);
             transport->response.status = 206;
             transport->response.headers.emplace("content-range", "bytes 0-2/10000");
             transport->stream_bytes = {std::byte{1}, std::byte{2}, std::byte{3}};
             FileNestClient client(std::move(fake), "http://localhost:8080", "secret");
             bool sink_called = false;
             CheckError(ErrorCode::invalid_response, [&] {
                 client.DownloadContent("x", {4096, 3},
                                        [&](std::span<const std::byte>) { sink_called = true; }, {});
             });
             Check(!sink_called, "mismatched bytes reached the hydration sink");
         }},
        {"client rejects short ranged responses", [] {
             FakeTransport* transport = nullptr;
             auto fake = MakeFake(&transport);
             transport->response.status = 206;
             transport->response.headers.emplace("content-range", "bytes 0-2/10000");
             transport->stream_bytes = {std::byte{1}, std::byte{2}};
             FileNestClient client(std::move(fake), "http://localhost:8080", "secret");
             CheckError(ErrorCode::server_unavailable, [&] {
                 client.DownloadContent("x", {0, 3}, [](std::span<const std::byte>) {}, {});
             });
         }},
    };

    std::size_t failures = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS  " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL  " << name << ": " << error.what() << '\n';
        }
    }
    std::cout << tests.size() - failures << '/' << tests.size() << " tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

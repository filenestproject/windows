#pragma once

#include <filesystem>
#include <memory>

namespace filenest {

class FileNestClient;

class SyncProvider final {
public:
    SyncProvider(FileNestClient& client, std::filesystem::path sync_root);
    ~SyncProvider();
    SyncProvider(const SyncProvider&) = delete;
    SyncProvider& operator=(const SyncProvider&) = delete;

    void RegisterAndConnect();
    void Populate();
    void Stop() noexcept;

    static void Unregister(const std::filesystem::path& sync_root);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace filenest

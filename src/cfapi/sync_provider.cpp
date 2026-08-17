#include "cfapi/sync_provider.hpp"

#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <cfapi.h>

#include "cfapi/filename.hpp"
#include "cfapi/placeholder_identity.hpp"
#include "cfapi/range.hpp"
#include "client/filenest_client.hpp"
#include "core/error.hpp"
#include "core/log.hpp"
#include "core/windows_error.hpp"
#include "core/windows_utf.hpp"
#include "model/protocol.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace filenest {
namespace {

constexpr std::uint64_t transfer_chunk_size = 1024U * 1024U;
constexpr std::int64_t windows_epoch_offset_ticks = 11644473600LL * 10'000'000LL;

ULONG TransferDataParameterSize() noexcept {
    return static_cast<ULONG>(FIELD_OFFSET(CF_OPERATION_PARAMETERS, TransferData) +
                              sizeof(CF_OPERATION_PARAMETERS{}.TransferData));
}

std::uint64_t RequestKeyValue(const CF_REQUEST_KEY& key) noexcept {
    static_assert(sizeof(CF_REQUEST_KEY) == sizeof(std::uint64_t));
    std::uint64_t value = 0;
    std::memcpy(&value, &key, sizeof(value));
    return value;
}

class FileHandle final {
public:
    explicit FileHandle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : handle_(handle) {}
    ~FileHandle() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    [[nodiscard]] HANDLE Get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE handle_;
};

class FindHandle final {
public:
    explicit FindHandle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : handle_(handle) {}
    ~FindHandle() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            FindClose(handle_);
        }
    }
    FindHandle(const FindHandle&) = delete;
    FindHandle& operator=(const FindHandle&) = delete;
    [[nodiscard]] explicit operator bool() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE handle_;
};

NTSTATUS StatusForError(const Error& error) noexcept {
    switch (error.code()) {
    case ErrorCode::authentication_failed:
        return STATUS_CLOUD_FILE_AUTHENTICATION_FAILED;
    case ErrorCode::server_unavailable:
        return STATUS_CLOUD_FILE_NETWORK_UNAVAILABLE;
    case ErrorCode::cancelled:
        return STATUS_CLOUD_FILE_REQUEST_CANCELED;
    case ErrorCode::remote_item_missing:
        return STATUS_CLOUD_FILE_UNSUCCESSFUL;
    case ErrorCode::invalid_response:
        return STATUS_CLOUD_FILE_METADATA_CORRUPT;
    default:
        return STATUS_CLOUD_FILE_UNSUCCESSFUL;
    }
}

std::optional<std::string> ExistingPlaceholderIdentity(const std::filesystem::path& path,
                                                       const RemoteItemType expected_type) {
    WIN32_FIND_DATAW find_data{};
    FindHandle find(FindFirstFileW(path.c_str(), &find_data));
    if (!find) {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            return std::nullopt;
        }
        throw Error(ErrorCode::filesystem_conflict,
                    "Could not inspect existing sync-root path: " + FormatWindowsError(code),
                    static_cast<int>(code));
    }
    const bool directory = (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (directory != (expected_type == RemoteItemType::folder)) {
        throw Error(ErrorCode::filesystem_conflict, "An existing sync-root entry has the wrong item type");
    }
    if ((CfGetPlaceholderStateFromFindData(&find_data) & CF_PLACEHOLDER_STATE_PLACEHOLDER) == 0) {
        throw Error(ErrorCode::filesystem_conflict,
                    "An ordinary local entry conflicts with a FileNest server item");
    }

    const DWORD open_flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    FileHandle file(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, open_flags, nullptr));
    if (!file) {
        const DWORD code = GetLastError();
        throw Error(ErrorCode::filesystem_conflict,
                    "Could not open an existing placeholder: " + FormatWindowsError(code),
                    static_cast<int>(code));
    }
    std::vector<std::byte> buffer(sizeof(CF_PLACEHOLDER_BASIC_INFO) + CF_PLACEHOLDER_MAX_FILE_IDENTITY_LENGTH);
    DWORD returned = 0;
    const HRESULT result = CfGetPlaceholderInfo(file.Get(), CF_PLACEHOLDER_INFO_BASIC,
                                                buffer.data(), static_cast<DWORD>(buffer.size()), &returned);
    if (FAILED(result)) {
        ThrowHresult(ErrorCode::filesystem_conflict, result, "Could not read an existing placeholder identity");
    }
    const auto* info = reinterpret_cast<const CF_PLACEHOLDER_BASIC_INFO*>(buffer.data());
    if (info->FileIdentityLength == 0 && directory) {
        return std::string{};
    }
    if (info->FileIdentityLength > CF_PLACEHOLDER_MAX_FILE_IDENTITY_LENGTH ||
        FIELD_OFFSET(CF_PLACEHOLDER_BASIC_INFO, FileIdentity) + info->FileIdentityLength > returned) {
        throw Error(ErrorCode::filesystem_conflict, "An existing placeholder has a malformed identity");
    }
    return DecodePlaceholderIdentity(std::as_bytes(std::span(info->FileIdentity, info->FileIdentityLength)));
}

} // namespace


class SyncProvider::Impl final {
public:
    Impl(FileNestClient& client, std::filesystem::path sync_root)
        : client_(client), sync_root_(std::move(sync_root)) {
        constexpr std::size_t worker_count = 2;
        workers_.reserve(worker_count);
        for (std::size_t index = 0; index < worker_count; ++index) {
            workers_.emplace_back([this](const std::stop_token token) { WorkerMain(token); });
        }
    }

    ~Impl() { Stop(); }

    void RegisterAndConnect() {
        if (connected_) {
            return;
        }
        std::error_code filesystem_error;
        std::filesystem::create_directories(sync_root_, filesystem_error);
        if (filesystem_error) {
            throw Error(ErrorCode::filesystem_conflict,
                        "Could not create the sync root: " + filesystem_error.message());
        }

        static constexpr std::array<std::byte, 8> root_identity{
            std::byte{'F'}, std::byte{'N'}, std::byte{'R'}, std::byte{'T'},
            std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0}};
        static constexpr GUID provider_id{0x7a410dc9, 0xcb54, 0x4e35,
                                          {0x91, 0xe7, 0x7b, 0x58, 0x93, 0xb4, 0x2b, 0x70}};
        CF_SYNC_REGISTRATION registration{};
        registration.StructSize = sizeof(registration);
        registration.ProviderName = L"FileNest";
        registration.ProviderVersion = L"0.1.0";
        registration.SyncRootIdentity = root_identity.data();
        registration.SyncRootIdentityLength = static_cast<DWORD>(root_identity.size());
        registration.ProviderId = provider_id;

        CF_SYNC_POLICIES policies{};
        policies.StructSize = sizeof(policies);
        policies.Hydration.Primary = CF_HYDRATION_POLICY_PARTIAL;
        policies.Hydration.Modifier = CF_HYDRATION_POLICY_MODIFIER_NONE;
        policies.Population.Primary = CF_POPULATION_POLICY_ALWAYS_FULL;
        policies.Population.Modifier = CF_POPULATION_POLICY_MODIFIER_NONE;
        policies.InSync = CF_INSYNC_POLICY_TRACK_ALL;
        policies.HardLink = CF_HARDLINK_POLICY_NONE;
        policies.PlaceholderManagement = CF_PLACEHOLDER_MANAGEMENT_POLICY_DEFAULT;

        const auto base_flags = static_cast<CF_REGISTER_FLAGS>(
            CF_REGISTER_FLAG_DISABLE_ON_DEMAND_POPULATION_ON_ROOT | CF_REGISTER_FLAG_MARK_IN_SYNC_ON_ROOT);
        HRESULT result = CfRegisterSyncRoot(sync_root_.c_str(), &registration, &policies, base_flags);
        if (result == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            const auto update_flags = static_cast<CF_REGISTER_FLAGS>(base_flags | CF_REGISTER_FLAG_UPDATE);
            result = CfRegisterSyncRoot(sync_root_.c_str(), &registration, &policies, update_flags);
        }
        if (FAILED(result)) {
            ThrowHresult(ErrorCode::cfapi_failure, result, "CfRegisterSyncRoot failed");
        }

        const CF_CALLBACK_REGISTRATION callbacks[]{
            {CF_CALLBACK_TYPE_FETCH_DATA, &FetchDataCallback},
            {CF_CALLBACK_TYPE_CANCEL_FETCH_DATA, &CancelFetchDataCallback},
            CF_CALLBACK_REGISTRATION_END,
        };
        result = CfConnectSyncRoot(sync_root_.c_str(), callbacks, this,
                                   CF_CONNECT_FLAG_REQUIRE_FULL_FILE_PATH, &connection_key_);
        if (FAILED(result)) {
            ThrowHresult(ErrorCode::cfapi_failure, result, "CfConnectSyncRoot failed");
        }
        connected_ = true;
        Log(LogLevel::info, "Registered and connected the FileNest CFAPI sync root");
    }

    void Populate() {
        if (!connected_) {
            throw Error(ErrorCode::cfapi_failure, "The sync root must be connected before population");
        }
        std::unordered_set<std::string> visited_folders;
        visited_folders.emplace("root");
        PopulateFolder("root", sync_root_, visited_folders, 0);
        Log(LogLevel::info, "Finished populating FileNest placeholders without downloading file contents");
    }

    void Stop() noexcept {
        if (shutting_down_.exchange(true)) {
            return;
        }
        {
            const std::lock_guard lock(queue_mutex_);
            for (auto& [key, weak_job] : jobs_) {
                static_cast<void>(key);
                if (const auto job = weak_job.lock()) {
                    job->stop_source.request_stop();
                }
            }
        }
        for (auto& worker : workers_) {
            worker.request_stop();
        }
        queue_condition_.notify_all();
        workers_.clear();
        if (connected_) {
            const HRESULT result = CfDisconnectSyncRoot(connection_key_);
            if (FAILED(result)) {
                Log(LogLevel::warning, "CfDisconnectSyncRoot failed during shutdown");
            }
            connected_ = false;
        }
    }

    static void Unregister(const std::filesystem::path& sync_root) {
        const HRESULT result = CfUnregisterSyncRoot(sync_root.c_str());
        if (FAILED(result)) {
            ThrowHresult(ErrorCode::cfapi_failure, result, "CfUnregisterSyncRoot failed");
        }
    }

private:
    struct HydrationJob final {
        CF_CONNECTION_KEY connection_key{};
        CF_TRANSFER_KEY transfer_key{};
        CF_REQUEST_KEY request_key{};
        std::optional<CORRELATION_VECTOR> correlation_vector;
        std::vector<std::byte> identity;
        std::uint64_t required_offset = 0;
        std::uint64_t required_length = 0;
        std::uint64_t file_size = 0;
        std::string safe_path;
        std::stop_source stop_source;
    };

    static void CALLBACK FetchDataCallback(const CF_CALLBACK_INFO* info,
                                           const CF_CALLBACK_PARAMETERS* parameters) noexcept {
        auto* provider = static_cast<Impl*>(info->CallbackContext);
        try {
            provider->OnFetchData(*info, *parameters);
        } catch (const std::exception& error) {
            Log(LogLevel::error, std::string("FETCH_DATA callback setup failed: ") + error.what());
            provider->CompleteFailure(*info, parameters->FetchData.RequiredFileOffset,
                                      parameters->FetchData.RequiredLength, STATUS_CLOUD_FILE_UNSUCCESSFUL);
        }
    }

    static void CALLBACK CancelFetchDataCallback(const CF_CALLBACK_INFO* info,
                                                 const CF_CALLBACK_PARAMETERS*) noexcept {
        auto* provider = static_cast<Impl*>(info->CallbackContext);
        provider->Cancel(info->RequestKey);
    }

    void OnFetchData(const CF_CALLBACK_INFO& info, const CF_CALLBACK_PARAMETERS& parameters) {
        if (shutting_down_) {
            CompleteFailure(info, parameters.FetchData.RequiredFileOffset,
                            parameters.FetchData.RequiredLength, STATUS_CLOUD_FILE_PROVIDER_TERMINATED);
            return;
        }
        if (info.FileIdentity == nullptr || info.FileIdentityLength == 0 ||
            info.FileSize.QuadPart < 0 || parameters.FetchData.RequiredFileOffset.QuadPart < 0) {
            throw Error(ErrorCode::invalid_response, "CFAPI supplied malformed fetch metadata");
        }

        auto job = std::make_shared<HydrationJob>();
        job->connection_key = info.ConnectionKey;
        job->transfer_key = info.TransferKey;
        job->request_key = info.RequestKey;
        if (info.CorrelationVector != nullptr) {
            job->correlation_vector = *info.CorrelationVector;
        }
        const auto* identity = static_cast<const std::byte*>(info.FileIdentity);
        job->identity.assign(identity, identity + info.FileIdentityLength);
        job->file_size = static_cast<std::uint64_t>(info.FileSize.QuadPart);
        job->required_offset = static_cast<std::uint64_t>(parameters.FetchData.RequiredFileOffset.QuadPart);
        if (parameters.FetchData.RequiredLength.QuadPart == CF_EOF) {
            if (job->required_offset > job->file_size) {
                throw Error(ErrorCode::invalid_response, "CFAPI fetch offset exceeds the file size");
            }
            job->required_length = job->file_size - job->required_offset;
        } else if (parameters.FetchData.RequiredLength.QuadPart <= 0) {
            throw Error(ErrorCode::invalid_response, "CFAPI supplied an invalid fetch length");
        } else {
            job->required_length = static_cast<std::uint64_t>(parameters.FetchData.RequiredLength.QuadPart);
        }
        if (info.NormalizedPath != nullptr) {
            job->safe_path = WideToUtf8(info.NormalizedPath);
        }

        {
            const std::lock_guard lock(queue_mutex_);
            jobs_[RequestKeyValue(job->request_key)] = job;
            queue_.push_back(job);
        }
        queue_condition_.notify_one();
        Log(LogLevel::debug,
            "FETCH_DATA queued path=" + job->safe_path + " offset=" + std::to_string(job->required_offset) +
                " length=" + std::to_string(job->required_length));
    }

    void Cancel(const CF_REQUEST_KEY request_key) noexcept {
        const std::lock_guard lock(queue_mutex_);
        if (const auto iterator = jobs_.find(RequestKeyValue(request_key)); iterator != jobs_.end()) {
            if (const auto job = iterator->second.lock()) {
                job->stop_source.request_stop();
                Log(LogLevel::debug, "CANCEL_FETCH_DATA received");
            }
        }
    }

    void WorkerMain(const std::stop_token worker_stop) noexcept {
        while (true) {
            std::shared_ptr<HydrationJob> job;
            {
                std::unique_lock lock(queue_mutex_);
                queue_condition_.wait(lock, worker_stop, [this] { return !queue_.empty(); });
                if (queue_.empty()) {
                    return;
                }
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            Hydrate(job);
            const std::lock_guard lock(queue_mutex_);
            jobs_.erase(RequestKeyValue(job->request_key));
        }
    }

    void Hydrate(const std::shared_ptr<HydrationJob>& job) noexcept {
        ByteRange range{};
        std::uint64_t transferred = 0;
        try {
            const auto remote_id = DecodePlaceholderIdentity(job->identity);
            range = AlignHydrationRange(job->required_offset, job->required_length, job->file_size);
            if (range.length == 0) {
                return;
            }

            std::vector<std::byte> pending;
            pending.reserve(static_cast<std::size_t>(transfer_chunk_size + 64U * 1024U));
            const auto transfer_pending = [&](const std::size_t length) {
                if (job->stop_source.stop_requested()) {
                    throw Error(ErrorCode::cancelled, "Hydration was cancelled");
                }
                TransferData(*job, range.offset + transferred,
                             std::span<const std::byte>(pending.data(), length));
                transferred += length;
                pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(length));
                LARGE_INTEGER total{};
                LARGE_INTEGER completed{};
                total.QuadPart = static_cast<LONGLONG>(range.length);
                completed.QuadPart = static_cast<LONGLONG>(transferred);
                static_cast<void>(CfReportProviderProgress(job->connection_key, job->transfer_key, total, completed));
            };

            client_.DownloadContent(remote_id, range,
                                    [&](const std::span<const std::byte> bytes) {
                                        pending.insert(pending.end(), bytes.begin(), bytes.end());
                                        while (pending.size() >= transfer_chunk_size) {
                                            transfer_pending(static_cast<std::size_t>(transfer_chunk_size));
                                        }
                                    },
                                    job->stop_source.get_token());
            if (!pending.empty()) {
                transfer_pending(pending.size());
            }
            if (transferred != range.length) {
                throw Error(ErrorCode::server_unavailable, "Hydration ended before the aligned range was complete");
            }
            Log(LogLevel::info,
                "Hydrated path=" + job->safe_path + " offset=" + std::to_string(range.offset) +
                    " length=" + std::to_string(range.length));
        } catch (const Error& error) {
            Log(LogLevel::error,
                "Hydration failed path=" + job->safe_path + " category=" +
                    std::string(ErrorCodeName(error.code())) + " detail=" + error.what());
            if (range.length == 0) {
                range = {job->required_offset, job->required_length};
            }
            if (transferred < range.length) {
                CompleteFailure(*job, range.offset + transferred, range.length - transferred, StatusForError(error));
            }
        } catch (const std::exception& error) {
            Log(LogLevel::error, "Hydration failed path=" + job->safe_path + " detail=" + error.what());
            if (range.length == 0) {
                range = {job->required_offset, job->required_length};
            }
            if (transferred < range.length) {
                CompleteFailure(*job, range.offset + transferred, range.length - transferred,
                                STATUS_CLOUD_FILE_UNSUCCESSFUL);
            }
        }
    }

    void TransferData(const HydrationJob& job,
                      const std::uint64_t offset,
                      const std::span<const std::byte> bytes) const {
        CF_OPERATION_INFO operation{};
        operation.StructSize = sizeof(operation);
        operation.Type = CF_OPERATION_TYPE_TRANSFER_DATA;
        operation.ConnectionKey = job.connection_key;
        operation.TransferKey = job.transfer_key;
        operation.RequestKey = job.request_key;
        operation.CorrelationVector = job.correlation_vector ? &*job.correlation_vector : nullptr;

        CF_OPERATION_PARAMETERS parameters{};
        parameters.ParamSize = TransferDataParameterSize();
        parameters.TransferData.Flags = CF_OPERATION_TRANSFER_DATA_FLAG_NONE;
        parameters.TransferData.CompletionStatus = STATUS_SUCCESS;
        parameters.TransferData.Buffer = bytes.data();
        parameters.TransferData.Offset.QuadPart = static_cast<LONGLONG>(offset);
        parameters.TransferData.Length.QuadPart = static_cast<LONGLONG>(bytes.size());
        const HRESULT result = CfExecute(&operation, &parameters);
        if (FAILED(result)) {
            ThrowHresult(ErrorCode::cfapi_failure, result, "CfExecute TRANSFER_DATA failed");
        }
    }

    void CompleteFailure(const HydrationJob& job,
                         const std::uint64_t offset,
                         const std::uint64_t length,
                         const NTSTATUS status) const noexcept {
        CF_CALLBACK_INFO callback{};
        callback.ConnectionKey = job.connection_key;
        callback.TransferKey = job.transfer_key;
        callback.RequestKey = job.request_key;
        callback.CorrelationVector = job.correlation_vector ? const_cast<CORRELATION_VECTOR*>(&*job.correlation_vector) : nullptr;
        LARGE_INTEGER range_offset{};
        LARGE_INTEGER range_length{};
        range_offset.QuadPart = static_cast<LONGLONG>(offset);
        range_length.QuadPart = static_cast<LONGLONG>(length);
        CompleteFailure(callback, range_offset, range_length, status);
    }

    void CompleteFailure(const CF_CALLBACK_INFO& info,
                         const LARGE_INTEGER offset,
                         const LARGE_INTEGER length,
                         const NTSTATUS status) const noexcept {
        CF_OPERATION_INFO operation{};
        operation.StructSize = sizeof(operation);
        operation.Type = CF_OPERATION_TYPE_TRANSFER_DATA;
        operation.ConnectionKey = info.ConnectionKey;
        operation.TransferKey = info.TransferKey;
        operation.RequestKey = info.RequestKey;
        operation.CorrelationVector = info.CorrelationVector;
        CF_OPERATION_PARAMETERS parameters{};
        parameters.ParamSize = TransferDataParameterSize();
        parameters.TransferData.Flags = CF_OPERATION_TRANSFER_DATA_FLAG_NONE;
        parameters.TransferData.CompletionStatus = status;
        parameters.TransferData.Buffer = nullptr;
        parameters.TransferData.Offset = offset;
        parameters.TransferData.Length = length;
        const HRESULT result = CfExecute(&operation, &parameters);
        if (FAILED(result)) {
            Log(LogLevel::warning, "CfExecute could not report a hydration failure");
        }
    }

    void PopulateFolder(const std::string& remote_parent,
                        const std::filesystem::path& local_parent,
                        std::unordered_set<std::string>& visited_folders,
                        const std::size_t depth) {
        if (depth > 256) {
            throw Error(ErrorCode::invalid_response, "Remote folder hierarchy exceeds 256 levels");
        }
        const auto items = client_.ListChildren(remote_parent);
        for (std::size_t left = 0; left < items.size(); ++left) {
            if (items[left].parent_id != remote_parent) {
                throw Error(ErrorCode::invalid_response, "Server returned an item for the wrong parent");
            }
            ValidateWindowsFilename(items[left].name);
            const auto left_name = Utf8ToWide(items[left].name);
            for (std::size_t right = 0; right < left; ++right) {
                const auto right_name = Utf8ToWide(items[right].name);
                if (CompareStringOrdinal(left_name.c_str(), static_cast<int>(left_name.size()),
                                         right_name.c_str(), static_cast<int>(right_name.size()), TRUE) == CSTR_EQUAL) {
                    throw Error(ErrorCode::filesystem_conflict,
                                "Server folder contains names that collide on case-insensitive Windows");
                }
            }
        }

        for (const auto& item : items) {
            const auto name = Utf8ToWide(item.name);
            const auto local_path = local_parent / name;
            const auto existing_identity = ExistingPlaceholderIdentity(local_path, item.type);
            if (existing_identity.has_value()) {
                if (item.type == RemoteItemType::file && *existing_identity != item.id) {
                    throw Error(ErrorCode::filesystem_conflict,
                                "An existing placeholder maps to a different remote item ID");
                }
            } else {
                CreatePlaceholder(local_parent, name, item);
            }
            if (item.type == RemoteItemType::folder) {
                if (!visited_folders.emplace(item.id).second) {
                    throw Error(ErrorCode::invalid_response, "Remote folder graph contains a cycle or duplicate folder ID");
                }
                PopulateFolder(item.id, local_path, visited_folders, depth + 1);
            }
        }
    }

    void CreatePlaceholder(const std::filesystem::path& local_parent,
                           const std::wstring& name,
                           const RemoteItem& item) const {
        const auto identity = EncodePlaceholderIdentity(item.id);
        const auto unix_ticks = ParseRfc3339Ticks(item.modified_at);
        if (unix_ticks > std::numeric_limits<std::int64_t>::max() - windows_epoch_offset_ticks) {
            throw Error(ErrorCode::invalid_response, "Remote timestamp cannot be represented as FILETIME");
        }
        const LONGLONG file_time = unix_ticks + windows_epoch_offset_ticks;
        CF_PLACEHOLDER_CREATE_INFO placeholder{};
        placeholder.RelativeFileName = name.c_str();
        placeholder.FsMetadata.BasicInfo.CreationTime.QuadPart = file_time;
        placeholder.FsMetadata.BasicInfo.LastAccessTime.QuadPart = file_time;
        placeholder.FsMetadata.BasicInfo.LastWriteTime.QuadPart = file_time;
        placeholder.FsMetadata.BasicInfo.ChangeTime.QuadPart = file_time;
        placeholder.FsMetadata.BasicInfo.FileAttributes = item.type == RemoteItemType::folder
                                                               ? FILE_ATTRIBUTE_DIRECTORY
                                                               : FILE_ATTRIBUTE_READONLY;
        placeholder.FsMetadata.FileSize.QuadPart = static_cast<LONGLONG>(item.size);
        placeholder.FileIdentity = identity.data();
        placeholder.FileIdentityLength = static_cast<DWORD>(identity.size());
        placeholder.Flags = static_cast<CF_PLACEHOLDER_CREATE_FLAGS>(CF_PLACEHOLDER_CREATE_FLAG_MARK_IN_SYNC |
            (item.type == RemoteItemType::folder ? CF_PLACEHOLDER_CREATE_FLAG_DISABLE_ON_DEMAND_POPULATION : 0));
        DWORD processed = 0;
        const HRESULT result = CfCreatePlaceholders(local_parent.c_str(), &placeholder, 1,
                                                    CF_CREATE_FLAG_STOP_ON_ERROR, &processed);
        if (FAILED(result) || processed != 1 || FAILED(placeholder.Result)) {
            const HRESULT detail = FAILED(placeholder.Result) ? placeholder.Result : result;
            ThrowHresult(ErrorCode::cfapi_failure, detail, "CfCreatePlaceholders failed");
        }
        Log(LogLevel::debug, "Created placeholder name=" + item.name + " remote_id=" + item.id);
    }

    FileNestClient& client_;
    std::filesystem::path sync_root_;
    CF_CONNECTION_KEY connection_key_{};
    bool connected_ = false;
    std::atomic_bool shutting_down_ = false;
    std::mutex queue_mutex_;
    std::condition_variable_any queue_condition_;
    std::deque<std::shared_ptr<HydrationJob>> queue_;
    std::unordered_map<std::uint64_t, std::weak_ptr<HydrationJob>> jobs_;
    std::vector<std::jthread> workers_;
};

SyncProvider::SyncProvider(FileNestClient& client, std::filesystem::path sync_root)
    : impl_(std::make_unique<Impl>(client, std::move(sync_root))) {}
SyncProvider::~SyncProvider() = default;
void SyncProvider::RegisterAndConnect() { impl_->RegisterAndConnect(); }
void SyncProvider::Populate() { impl_->Populate(); }
void SyncProvider::Stop() noexcept { impl_->Stop(); }
void SyncProvider::Unregister(const std::filesystem::path& sync_root) { Impl::Unregister(sync_root); }

} // namespace filenest

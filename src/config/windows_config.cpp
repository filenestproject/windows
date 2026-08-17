#include "config/windows_config.hpp"

#include "core/error.hpp"
#include "core/windows_error.hpp"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <fstream>
#include <sstream>

namespace filenest {

std::filesystem::path ConfigFilePath() {
    PWSTR raw_path = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &raw_path);
    if (FAILED(result)) {
        ThrowHresult(ErrorCode::invalid_configuration, result, "Could not locate LocalAppData");
    }
    const std::filesystem::path path(raw_path);
    CoTaskMemFree(raw_path);
    return path / L"FileNest" / L"config.ini";
}

Config LoadConfigFile() {
    const auto path = ConfigFilePath();
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw Error(ErrorCode::invalid_configuration,
                    "FileNest is not configured. Run 'filenest configure' first");
    }
    std::ostringstream contents;
    contents << stream.rdbuf();
    if (!stream.good() && !stream.eof()) {
        throw Error(ErrorCode::invalid_configuration, "Could not read the FileNest configuration file");
    }
    return ParseConfig(contents.str());
}

void SaveConfigFile(const Config& config) {
    const auto path = ConfigFilePath();
    std::error_code filesystem_error;
    std::filesystem::create_directories(path.parent_path(), filesystem_error);
    if (filesystem_error) {
        throw Error(ErrorCode::invalid_configuration,
                    "Could not create the configuration directory: " + filesystem_error.message());
    }
    auto temporary = path;
    temporary += L".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        const auto serialized = SerializeConfig(config);
        stream.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        stream.flush();
        if (!stream) {
            throw Error(ErrorCode::invalid_configuration, "Could not write the FileNest configuration file");
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        DeleteFileW(temporary.c_str());
        throw Error(ErrorCode::invalid_configuration,
                    "Could not install the FileNest configuration file: " + FormatWindowsError(code),
                    static_cast<int>(code));
    }
}

} // namespace filenest

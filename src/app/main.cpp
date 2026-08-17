#include "cfapi/sync_provider.hpp"
#include "client/filenest_client.hpp"
#include "client/winhttp_transport.hpp"
#include "config/credential_store.hpp"
#include "config/windows_config.hpp"
#include "core/error.hpp"
#include "core/log.hpp"
#include "core/windows_error.hpp"
#include "core/windows_utf.hpp"

#include <windows.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

HANDLE stop_event = nullptr;

BOOL WINAPI ConsoleHandler(const DWORD control_type) {
    if ((control_type == CTRL_C_EVENT || control_type == CTRL_BREAK_EVENT || control_type == CTRL_CLOSE_EVENT) &&
        stop_event != nullptr) {
        SetEvent(stop_event);
        return TRUE;
    }
    return FALSE;
}

void PrintUsage() {
    std::cout <<
        "FileNest Windows sync provider 0.1.0 (read-only)\n\n"
        "Usage:\n"
        "  filenest configure --server <http[s]://host:port> --sync-root <absolute-path>\n"
        "  filenest run\n"
        "  filenest unregister\n"
        "  filenest help\n\n"
        "The configure command prompts for the bearer token and stores it in Windows Credential Manager.\n";
}

std::string PromptForToken() {
    std::wcout << L"Bearer token (input hidden): " << std::flush;
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD original_mode = 0;
    const bool console = input != INVALID_HANDLE_VALUE && GetConsoleMode(input, &original_mode) != FALSE;
    if (console) {
        SetConsoleMode(input, original_mode & ~ENABLE_ECHO_INPUT);
    }
    std::wstring token;
    std::getline(std::wcin, token);
    if (console) {
        SetConsoleMode(input, original_mode);
    }
    std::wcout << L'\n';
    auto utf8 = filenest::WideToUtf8(token);
    SecureZeroMemory(token.data(), token.size() * sizeof(wchar_t));
    return utf8;
}

std::optional<std::string> ReadDevelopmentToken() {
    const DWORD required = GetEnvironmentVariableW(L"FILENEST_TOKEN", nullptr, 0);
    if (required == 0) {
        return std::nullopt;
    }
    std::wstring value(required, L'\0');
    const DWORD written = GetEnvironmentVariableW(L"FILENEST_TOKEN", value.data(), required);
    if (written == 0 || written >= required) {
        throw filenest::Error(filenest::ErrorCode::invalid_configuration,
                              "Could not read the FILENEST_TOKEN environment variable");
    }
    value.resize(written);
    auto utf8 = filenest::WideToUtf8(value);
    SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t));
    return utf8;
}

std::string LoadToken() {
    if (auto token = filenest::CredentialStore::LoadToken()) {
        return std::move(*token);
    }
    if (auto token = ReadDevelopmentToken()) {
        filenest::Log(filenest::LogLevel::warning,
                      "Using FILENEST_TOKEN from the environment (development-only; run configure for Credential Manager storage)");
        return std::move(*token);
    }
    throw filenest::Error(filenest::ErrorCode::invalid_configuration,
                          "No bearer token is stored. Run 'filenest configure' first");
}

int Configure(const std::vector<std::wstring>& arguments) {
    std::optional<std::string> server;
    std::optional<std::filesystem::path> sync_root;
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        if (arguments[index] == L"--server" && index + 1 < arguments.size()) {
            server = filenest::WideToUtf8(arguments[++index]);
        } else if (arguments[index] == L"--sync-root" && index + 1 < arguments.size()) {
            sync_root = std::filesystem::path(arguments[++index]);
        } else {
            throw filenest::Error(filenest::ErrorCode::invalid_configuration,
                                  "Unknown or incomplete configure option");
        }
    }
    if (!server || !sync_root) {
        throw filenest::Error(filenest::ErrorCode::invalid_configuration,
                              "configure requires --server and --sync-root");
    }
    filenest::Config config{*server, *sync_root};
    filenest::ValidateConfig(config);
    auto token = PromptForToken();
    filenest::CredentialStore::SaveToken(token);
    SecureZeroMemory(token.data(), token.size());
    filenest::SaveConfigFile(config);
    std::cout << "Configuration saved to " << filenest::WideToUtf8(filenest::ConfigFilePath().wstring()) << '\n';
    std::cout << "The bearer token was stored in Windows Credential Manager.\n";
    return 0;
}

int Run() {
    const auto config = filenest::LoadConfigFile();
    auto token = LoadToken();
    filenest::FileNestClient client(std::make_unique<filenest::WinHttpTransport>(), config.server_url, token);
    SecureZeroMemory(token.data(), token.size());
    const auto server = client.GetServerInfo();
    filenest::Log(filenest::LogLevel::info,
                  "Connected to server name=" + server.name + " protocol=" + std::to_string(server.protocol_version));
    if (server.capabilities.write) {
        filenest::Log(filenest::LogLevel::warning,
                      "Server advertises writes, but this Windows client remains intentionally read-only");
    }

    filenest::SyncProvider provider(client, config.sync_root);
    provider.RegisterAndConnect();
    provider.Populate();

    stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_event == nullptr) {
        const DWORD code = GetLastError();
        throw filenest::Error(filenest::ErrorCode::cfapi_failure,
                              "Could not create the shutdown event: " + filenest::FormatWindowsError(code),
                              static_cast<int>(code));
    }
    if (!SetConsoleCtrlHandler(&ConsoleHandler, TRUE)) {
        const DWORD code = GetLastError();
        CloseHandle(stop_event);
        stop_event = nullptr;
        throw filenest::Error(filenest::ErrorCode::cfapi_failure,
                              "Could not install the console handler: " + filenest::FormatWindowsError(code),
                              static_cast<int>(code));
    }
    std::cout << "FileNest is running. Keep this window open for hydration; press Ctrl+C to stop.\n";
    WaitForSingleObject(stop_event, INFINITE);
    SetConsoleCtrlHandler(&ConsoleHandler, FALSE);
    CloseHandle(stop_event);
    stop_event = nullptr;
    provider.Stop();
    return 0;
}

int Unregister() {
    const auto config = filenest::LoadConfigFile();
    filenest::SyncProvider::Unregister(config.sync_root);
    std::cout << "Unregistered the FileNest sync root. Unhydrated placeholders were removed by Windows; "
                 "hydrated files remain as ordinary local files.\n";
    return 0;
}

} // namespace

int wmain(const int argc, wchar_t* argv[]) {
    SetConsoleOutputCP(CP_UTF8);
    try {
        if (argc < 2) {
            PrintUsage();
            return 2;
        }
        const std::wstring_view command(argv[1]);
        if (command == L"help" || command == L"--help" || command == L"-h") {
            PrintUsage();
            return 0;
        }
        if (command == L"configure") {
            std::vector<std::wstring> arguments;
            for (int index = 2; index < argc; ++index) {
                arguments.emplace_back(argv[index]);
            }
            return Configure(arguments);
        }
        if (command == L"run") {
            if (argc != 2) {
                throw filenest::Error(filenest::ErrorCode::invalid_configuration, "run takes no arguments");
            }
            return Run();
        }
        if (command == L"unregister") {
            if (argc != 2) {
                throw filenest::Error(filenest::ErrorCode::invalid_configuration, "unregister takes no arguments");
            }
            return Unregister();
        }
        PrintUsage();
        return 2;
    } catch (const filenest::Error& error) {
        std::cerr << "FileNest error [" << filenest::ErrorCodeName(error.code()) << "]: " << error.what() << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Unexpected FileNest error: " << error.what() << '\n';
        return 1;
    }
}

#include "config/credential_store.hpp"

#include "core/error.hpp"
#include "core/windows_error.hpp"

#include <windows.h>
#include <wincred.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace filenest {
namespace {

constexpr wchar_t credential_target[] = L"FileNest.Windows/v0-bearer-token";

void ValidateToken(const std::string_view token) {
    if (token.empty() || token.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE ||
        std::any_of(token.begin(), token.end(), [](const unsigned char character) {
            return character < 0x21U || character > 0x7eU;
        })) {
        throw Error(ErrorCode::invalid_configuration,
                    "Bearer token must be non-empty visible ASCII and fit in Credential Manager");
    }
}

} // namespace


void CredentialStore::SaveToken(const std::string_view token) {
    ValidateToken(token);
    std::vector<unsigned char> secret(token.begin(), token.end());
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t*>(credential_target);
    credential.CredentialBlobSize = static_cast<DWORD>(secret.size());
    credential.CredentialBlob = secret.data();
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<wchar_t*>(L"FileNest bearer token");
    if (!CredWriteW(&credential, 0)) {
        const DWORD code = GetLastError();
        SecureZeroMemory(secret.data(), secret.size());
        throw Error(ErrorCode::invalid_configuration,
                    "Could not store the bearer token in Windows Credential Manager: " + FormatWindowsError(code),
                    static_cast<int>(code));
    }
    SecureZeroMemory(secret.data(), secret.size());
}

std::optional<std::string> CredentialStore::LoadToken() {
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(credential_target, CRED_TYPE_GENERIC, 0, &credential)) {
        const DWORD code = GetLastError();
        if (code == ERROR_NOT_FOUND) {
            return std::nullopt;
        }
        throw Error(ErrorCode::invalid_configuration,
                    "Could not read the bearer token from Windows Credential Manager: " + FormatWindowsError(code),
                    static_cast<int>(code));
    }
    std::string token(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    CredFree(credential);
    ValidateToken(token);
    return token;
}

void CredentialStore::DeleteToken() {
    if (!CredDeleteW(credential_target, CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND) {
        const DWORD code = GetLastError();
        throw Error(ErrorCode::invalid_configuration,
                    "Could not delete the FileNest credential: " + FormatWindowsError(code),
                    static_cast<int>(code));
    }
}

} // namespace filenest

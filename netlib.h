
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <wininet.h>
#include <wincrypt.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace netlib {

struct Options {
    bool direct = false;
    bool insecure = false;
    unsigned timeoutSeconds = 300;
};

namespace detail {

inline void setError(std::string* error, const char* format, ...) {
    if (!error) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    *error = buffer;
}

inline std::string trim(std::string value) {
    size_t start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return std::string();
    }
    size_t end = value.find_last_not_of(" \t\r\n");
    return value.substr(start, end - start + 1);
}

inline HINTERNET openSession(const Options& options) {
    DWORD accessType = options.direct ? INTERNET_OPEN_TYPE_DIRECT
                                      : INTERNET_OPEN_TYPE_PRECONFIG;
    const char* userAgent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64)";
    HINTERNET session = InternetOpenA(userAgent, accessType, nullptr, nullptr, 0);
    if (!session && !options.direct) {
        session = InternetOpenA(userAgent, INTERNET_OPEN_TYPE_DIRECT,
                                nullptr, nullptr, 0);
    }
    if (!session) {
        return nullptr;
    }

    unsigned seconds = options.timeoutSeconds ? options.timeoutSeconds : 300;
    DWORD timeoutMs = static_cast<DWORD>(seconds) * 1000u;
    DWORD connectMs = timeoutMs;
    if (connectMs > 15000u) {
        connectMs = 15000u;
    }
    if (connectMs < 1000u) {
        connectMs = 1000u;
    }
    InternetSetOptionA(session, INTERNET_OPTION_CONNECT_TIMEOUT,
                       &connectMs, sizeof(connectMs));
    InternetSetOptionA(session, INTERNET_OPTION_SEND_TIMEOUT,
                       &timeoutMs, sizeof(timeoutMs));
    InternetSetOptionA(session, INTERNET_OPTION_RECEIVE_TIMEOUT,
                       &timeoutMs, sizeof(timeoutMs));
    return session;
}

inline DWORD requestFlags(const std::string& url, const Options& options) {
    DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                  INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_UI;
    if (url.size() >= 8 && (url[4] == 's' || url[4] == 'S')) {
        flags |= INTERNET_FLAG_SECURE;
    }
    if (options.insecure) {
        flags |= INTERNET_FLAG_IGNORE_CERT_CN_INVALID |
                 INTERNET_FLAG_IGNORE_CERT_DATE_INVALID;
    }
    return flags;
}

inline bool statusIsOk(HINTERNET urlHandle) {
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!HttpQueryInfoA(urlHandle,
                        HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                        &status, &size, nullptr)) {
        return true;
    }
    return status == 200 || status == 206;
}

inline bool readContentLength(HINTERNET urlHandle,
                              unsigned long long* expected) {
    *expected = 0;
    char value[32] = {0};
    DWORD size = sizeof(value);
    if (!HttpQueryInfoA(urlHandle, HTTP_QUERY_CONTENT_LENGTH, value,
                        &size, nullptr)) {
        return false;
    }
    if (size >= sizeof(value)) {
        size = sizeof(value) - 1;
    }
    value[size] = '\0';
    *expected = strtoull(value, nullptr, 10);
    return true;
}

inline void hexDigestToLower(const unsigned char digest[32], char out[65]) {
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[i * 2] = digits[digest[i] >> 4];
        out[i * 2 + 1] = digits[digest[i] & 0x0F];
    }
    out[64] = '\0';
}

inline bool sha256File(const std::string& path, char out[65]) {
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextA(&provider, nullptr, nullptr, PROV_RSA_AES,
                              CRYPT_VERIFYCONTEXT)) {
        if (!CryptAcquireContextA(&provider, nullptr, nullptr, PROV_RSA_FULL,
                                  CRYPT_VERIFYCONTEXT)) {
            return false;
        }
    }

    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) {
        FILE* file = fopen(path.c_str(), "rb");
        if (file) {
            unsigned char buffer[8192];
            size_t count = 0;
            bool hashOk = true;
            while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0) {
                if (!CryptHashData(hash, buffer, static_cast<DWORD>(count), 0)) {
                    hashOk = false;
                    break;
                }
            }
            fclose(file);

            if (hashOk) {
                unsigned char digest[32];
                DWORD digestSize = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &digestSize, 0) &&
                    digestSize == sizeof(digest)) {
                    hexDigestToLower(digest, out);
                    ok = true;
                }
            }
        }
        CryptDestroyHash(hash);
    }
    CryptReleaseContext(provider, 0);
    return ok;
}

}

inline bool downloadFile(const std::string& url, const std::string& destPath,
                         const Options& options = Options(),
                         std::string* error = nullptr) {
    if (url.empty() || destPath.empty()) {
        detail::setError(error, "url and output path are required");
        return false;
    }

    HINTERNET session = detail::openSession(options);
    if (!session) {
        detail::setError(error, "could not open WinINet session (error %lu)",
                         static_cast<unsigned long>(GetLastError()));
        return false;
    }

    const char* headers = "Accept: */*\r\nAccept-Encoding: identity\r\n";
    HINTERNET request = InternetOpenUrlA(
        session, url.c_str(), headers, -1,
        detail::requestFlags(url, options), 0);
    if (!request) {
        detail::setError(error, "could not open url (error %lu): %s",
                         static_cast<unsigned long>(GetLastError()),
                         url.c_str());
        InternetCloseHandle(session);
        return false;
    }

    if (!detail::statusIsOk(request)) {
        detail::setError(error, "server returned a non-success status: %s",
                         url.c_str());
        InternetCloseHandle(request);
        InternetCloseHandle(session);
        return false;
    }

    unsigned long long expected = 0;
    detail::readContentLength(request, &expected);

    HANDLE file = CreateFileA(destPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        detail::setError(error, "could not create file (error %lu): %s",
                         static_cast<unsigned long>(GetLastError()),
                         destPath.c_str());
        InternetCloseHandle(request);
        InternetCloseHandle(session);
        return false;
    }

    unsigned seconds = options.timeoutSeconds ? options.timeoutSeconds : 300;
    const unsigned long long timeoutMs =
        static_cast<unsigned long long>(seconds) * 1000ULL;
    const unsigned long long started = GetTickCount64();
    unsigned long long total = 0;
    bool ok = true;
    unsigned char buffer[8192];

    for (;;) {
        if (timeoutMs && GetTickCount64() - started > timeoutMs) {
            detail::setError(error, "download timed out after %u seconds: %s",
                             seconds, url.c_str());
            ok = false;
            break;
        }

        DWORD received = 0;
        if (!InternetReadFile(request, buffer, sizeof(buffer), &received)) {
            detail::setError(error, "read failed (error %lu) after %llu bytes: %s",
                             static_cast<unsigned long>(GetLastError()),
                             total, url.c_str());
            ok = false;
            break;
        }
        if (received == 0) {
            break;
        }

        DWORD written = 0;
        if (!WriteFile(file, buffer, received, &written, nullptr) ||
            written != received) {
            detail::setError(error, "write failed (error %lu): %s",
                             static_cast<unsigned long>(GetLastError()),
                             destPath.c_str());
            ok = false;
            break;
        }
        total += received;
    }

    FlushFileBuffers(file);
    CloseHandle(file);
    InternetCloseHandle(request);
    InternetCloseHandle(session);

    if (ok && expected != 0 && total != expected) {
        detail::setError(error, "incomplete download: got %llu of %llu bytes",
                         total, expected);
        ok = false;
    }
    if (ok && total == 0) {
        detail::setError(error, "server returned an empty response: %s",
                         url.c_str());
        ok = false;
    }
    if (!ok) {
        DeleteFileA(destPath.c_str());
    }
    return ok;
}

inline bool fetchText(const std::string& url, std::string& out,
                      const Options& options = Options(),
                      std::string* error = nullptr,
                      size_t maxBytes = 65536) {
    out.clear();
    if (url.empty()) {
        detail::setError(error, "url is required");
        return false;
    }

    HINTERNET session = detail::openSession(options);
    if (!session) {
        detail::setError(error, "could not open WinINet session (error %lu)",
                         static_cast<unsigned long>(GetLastError()));
        return false;
    }

    HINTERNET request = InternetOpenUrlA(
        session, url.c_str(), nullptr, 0,
        detail::requestFlags(url, options), 0);
    if (!request) {
        detail::setError(error, "could not open url (error %lu): %s",
                         static_cast<unsigned long>(GetLastError()),
                         url.c_str());
        InternetCloseHandle(session);
        return false;
    }

    if (!detail::statusIsOk(request)) {
        detail::setError(error, "server returned a non-success status: %s",
                         url.c_str());
        InternetCloseHandle(request);
        InternetCloseHandle(session);
        return false;
    }

    bool ok = true;
    char buffer[1024];
    for (;;) {
        DWORD received = 0;
        if (!InternetReadFile(request, buffer, sizeof(buffer), &received)) {
            detail::setError(error, "read failed (error %lu): %s",
                             static_cast<unsigned long>(GetLastError()),
                             url.c_str());
            ok = false;
            break;
        }
        if (received == 0) {
            break;
        }
        if (out.size() + received > maxBytes) {
            detail::setError(error, "text response exceeds %zu bytes: %s",
                             maxBytes, url.c_str());
            ok = false;
            break;
        }
        out.append(buffer, received);
    }

    InternetCloseHandle(request);
    InternetCloseHandle(session);

    if (!ok) {
        out.clear();
        return false;
    }
    out = detail::trim(out);
    if (out.empty()) {
        detail::setError(error, "server returned empty text: %s", url.c_str());
        return false;
    }
    return true;
}

inline bool isValidSha256Hex(const std::string& value) {
    if (value.size() != 64) {
        return false;
    }
    for (char ch : value) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
              (ch >= 'A' && ch <= 'F'))) {
            return false;
        }
    }
    return true;
}

inline bool sha256FileMatches(const std::string& path,
                              const std::string& expected,
                              std::string* error = nullptr) {
    if (!isValidSha256Hex(expected)) {
        detail::setError(error, "expected SHA-256 must be 64 hex characters");
        return false;
    }
    char actual[65] = {0};
    if (!detail::sha256File(path, actual)) {
        detail::setError(error, "could not compute SHA-256 for: %s",
                         path.c_str());
        return false;
    }
    if (_stricmp(actual, expected.c_str()) != 0) {
        detail::setError(error, "SHA-256 mismatch: expected %s, got %s",
                         expected.c_str(), actual);
        return false;
    }
    return true;
}

inline bool isPeFile(const std::string& path, std::string* error = nullptr) {
    FILE* file = fopen(path.c_str(), "rb");
    if (!file) {
        detail::setError(error, "could not open file: %s", path.c_str());
        return false;
    }

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);

    unsigned char header[64] = {0};
    if (size < 64 ||
        fread(header, 1, sizeof(header), file) != sizeof(header) ||
        header[0] != 'M' || header[1] != 'Z') {
        fclose(file);
        detail::setError(error, "not a PE file (missing MZ header): %s",
                         path.c_str());
        return false;
    }

    DWORD peOffset = static_cast<DWORD>(header[0x3C]) |
                     (static_cast<DWORD>(header[0x3D]) << 8) |
                     (static_cast<DWORD>(header[0x3E]) << 16) |
                     (static_cast<DWORD>(header[0x3F]) << 24);
    if (static_cast<unsigned long>(peOffset) + 4u >
        static_cast<unsigned long>(size)) {
        fclose(file);
        detail::setError(error, "invalid PE header offset: %s", path.c_str());
        return false;
    }

    fseek(file, static_cast<long>(peOffset), SEEK_SET);
    unsigned char pe[4] = {0};
    if (fread(pe, 1, sizeof(pe), file) != sizeof(pe) ||
        pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
        fclose(file);
        detail::setError(error, "invalid PE signature: %s", path.c_str());
        return false;
    }
    fclose(file);
    return true;
}

}

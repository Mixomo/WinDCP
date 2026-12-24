#include "util.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <deque>

void NewUuid(uint8_t out[16]) {
    BCryptGenRandom(nullptr, out, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    out[6] = (uint8_t)((out[6] & 0x0F) | 0x40);   // version 4
    out[8] = (uint8_t)((out[8] & 0x3F) | 0x80);   // RFC 4122 variant
}

std::string UuidUrn(const uint8_t u[16]) {
    char buf[64];
    snprintf(buf, sizeof(buf),
             "urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    return buf;
}

std::string Sha1Base64File(const std::wstring& path, uint64_t& size, const std::function<bool(uint64_t)>& tick) {
    size = 0;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string result;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<uint8_t> buf(1 << 20);
        DWORD got = 0;
        bool ok = true;
        while (ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr) && got > 0) {
            BCryptHashData(hash, buf.data(), got, 0);
            size += got;
            if (tick && !tick(got)) { ok = false; break; }
        }
        uint8_t digest[20] = {};
        if (BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0 && ok) {
            DWORD n = 0;
            CryptBinaryToStringA(digest, sizeof(digest), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n);
            std::string s(n, '\0');
            CryptBinaryToStringA(digest, sizeof(digest), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &s[0], &n);
            s.resize(std::strlen(s.c_str()));   // drop the terminator only; keep base64 '=' padding
            result = s;
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return result;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::string SafeFileName(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' ||
            c == '?' || c == '*')
            out += '_';
        else
            out += (char)c;
    }
    // a name longer than the file system takes would make the folder or a file beside it fail; cut between characters
    constexpr size_t kLongest = 180;
    if (out.size() > kLongest) {
        size_t n = kLongest;
        while (n > 0 && ((unsigned char)out[n] & 0xC0) == 0x80) --n;
        out.resize(n);
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    return out.empty() ? std::string("DCP") : out;
}

std::string IsoNow() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_s(&tm, &t);
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S+00:00", &tm);   // UTC, as the SMPTE documents expect
    return buf;
}

namespace {
std::mutex g_logMutex;
std::deque<std::string> g_log;
size_t g_logBase = 0;   // index of g_log.front()
}

void LogLine(const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char ts[32];
    snprintf(ts, sizeof(ts), "%02d:%02d:%02d ", st.wHour, st.wMinute, st.wSecond);
    g_log.push_back(ts + msg);
    while (g_log.size() > 5000) { g_log.pop_front(); ++g_logBase; }
}

std::vector<std::string> TakeLogLines(size_t from, size_t& next) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    std::vector<std::string> out;
    if (from < g_logBase) from = g_logBase;
    for (size_t i = from - g_logBase; i < g_log.size(); ++i) out.push_back(g_log[i]);
    next = g_logBase + g_log.size();
    return out;
}

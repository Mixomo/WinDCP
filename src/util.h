// Small helpers shared by the pipeline: UUIDs, SHA-1 digests, string/path conversion, logging.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Random RFC 4122 version-4 UUID as 16 bytes and as "urn:uuid:xxxxxxxx-xxxx-..." text.
void NewUuid(uint8_t out[16]);
std::string UuidUrn(const uint8_t uuid[16]);
// Base64 SHA-1 of a file (DCP PKL hash), empty on error. `size` receives the file size.
// `tick`, when given, gets the bytes of each block read; returning false stops the digest (an empty string).
std::string Sha1Base64File(const std::wstring& path, uint64_t& size, const std::function<bool(uint64_t)>& tick = {});

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
// Replaces characters that are not allowed in a folder name.
std::string SafeFileName(const std::string& s);
// ISO-8601 timestamp (local time, UTC offset) used in DCP XML.
std::string IsoNow();
// Thread-safe log line, shown in the UI and in the text log.
void LogLine(const std::string& msg);
std::vector<std::string> TakeLogLines(size_t from, size_t& next);

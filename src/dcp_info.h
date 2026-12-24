// What a DCP folder holds, read from its XML and MXF headers without checking or decoding anything.
#pragma once

#include <string>
#include <utility>
#include <vector>

struct DcpInfoGroup {
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;   // label, value
};

// Empty when the folder holds no readable composition. Texts come in the current language.
// `keyPath` (a KDM or a _KEYS.txt, may be empty) opens the subtitles of an encrypted DCP; the key file beside the folder is found by itself.
std::vector<DcpInfoGroup> ReadDcpInfo(const std::wstring& folder, const std::wstring& keyPath);

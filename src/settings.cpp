#include "settings.h"
#include "i18n.h"

#include "util.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <map>
#include <set>

AppSettings& Settings() {
    static AppSettings s;
    return s;
}

static std::wstring SettingsPath() {
    PWSTR appdata = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
        dir = std::wstring(appdata) + L"\\WinDCP";
        CoTaskMemFree(appdata);
    }
    if (dir.empty()) return L"";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

void LoadSettings() {
    const std::wstring path = SettingsPath();
    if (path.empty()) return;
    AppSettings& s = Settings();
    s.language = (int)GetPrivateProfileIntW(L"ui", L"language", -1, path.c_str());
    SetLang(s.language >= 0 ? (s.language == 1 ? Lang::Es : Lang::En) : SystemLang());   // before anything is logged
    s.guiScalePct = std::clamp((int)GetPrivateProfileIntW(L"ui", L"guiScale", 100, path.c_str()), 75, 200);
    s.fontScalePct = std::clamp((int)GetPrivateProfileIntW(L"ui", L"fontScale", 100, path.c_str()), 70, 160);
    wchar_t family[256] = {};
    GetPrivateProfileStringW(L"ui", L"fontFamily", L"", family, 256, path.c_str());
    s.fontFamily = WideToUtf8(family);
    wchar_t dev[256] = {};
    GetPrivateProfileStringW(L"player", L"audioDevice", L"", dev, 256, path.c_str());
    s.audioDevice = WideToUtf8(dev);
    s.monitorProfile = std::clamp((int)GetPrivateProfileIntW(L"player", L"monitorProfile", 0, path.c_str()), 0, 2);
    s.audioDelayMs = std::clamp((int)GetPrivateProfileIntW(L"player", L"audioDelayMs", 0, path.c_str()), -500, 500);
    s.timelineScalePct = std::clamp((int)GetPrivateProfileIntW(L"timeline", L"trackScale", 100, path.c_str()), 60, 250);
    s.timelineMagnet = GetPrivateProfileIntW(L"timeline", L"magnet", 1, path.c_str()) != 0;
    s.sounds = GetPrivateProfileIntW(L"ui", L"sounds", 1, path.c_str()) != 0;
    s.timelineHeight = std::clamp((int)GetPrivateProfileIntW(L"timeline", L"height", 530, path.c_str()), 160, 1200);
    wchar_t lanes[1024] = {};
    GetPrivateProfileStringW(L"timeline", L"lanes", L"", lanes, 1024, path.c_str());
    s.timelineLanes = WideToUtf8(lanes);
    LogLine(std::string(tr("Ajustes leídos de ", "Settings read from ")) + WideToUtf8(path));
}

void SaveSettings() {
    const std::wstring path = SettingsPath();
    if (path.empty()) return;
    const AppSettings& s = Settings();
    WritePrivateProfileStringW(L"ui", L"language", std::to_wstring(s.language).c_str(), path.c_str());
    WritePrivateProfileStringW(L"ui", L"guiScale", std::to_wstring(s.guiScalePct).c_str(), path.c_str());
    WritePrivateProfileStringW(L"ui", L"fontScale", std::to_wstring(s.fontScalePct).c_str(), path.c_str());
    WritePrivateProfileStringW(L"ui", L"fontFamily", Utf8ToWide(s.fontFamily).c_str(), path.c_str());
    WritePrivateProfileStringW(L"timeline", L"trackScale", std::to_wstring(s.timelineScalePct).c_str(), path.c_str());
    WritePrivateProfileStringW(L"timeline", L"magnet", s.timelineMagnet ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"ui", L"sounds", s.sounds ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"timeline", L"height", std::to_wstring(s.timelineHeight).c_str(), path.c_str());
    WritePrivateProfileStringW(L"timeline", L"lanes", Utf8ToWide(s.timelineLanes).c_str(), path.c_str());
    WritePrivateProfileStringW(L"player", L"audioDevice", Utf8ToWide(s.audioDevice).c_str(), path.c_str());
    WritePrivateProfileStringW(L"player", L"monitorProfile", std::to_wstring(s.monitorProfile).c_str(), path.c_str());
    WritePrivateProfileStringW(L"player", L"audioDelayMs", std::to_wstring(s.audioDelayMs).c_str(), path.c_str());
}

// Registry "Fonts" key maps "Family Name (TrueType)" to a file name (relative to C:\Windows\Fonts).
static std::map<std::string, std::string> RegistryFontFiles() {
    std::map<std::string, std::string> files;
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return files;
    for (DWORD i = 0;; ++i) {
        wchar_t name[512];
        wchar_t value[1024];
        DWORD nameLen = 512, valueBytes = sizeof(value);
        DWORD type = 0;
        if (RegEnumValueW(key, i, name, &nameLen, nullptr, &type, reinterpret_cast<BYTE*>(value), &valueBytes) !=
            ERROR_SUCCESS)
            break;
        if (type != REG_SZ) continue;
        files[WideToUtf8(name)] = WideToUtf8(value);
    }
    RegCloseKey(key);
    return files;
}

static std::string FontFolder() {
    wchar_t dir[MAX_PATH] = {};
    GetWindowsDirectoryW(dir, MAX_PATH);
    return WideToUtf8(dir) + "\\Fonts\\";
}

std::string FontFileForFamily(const std::string& family) {
    if (family.empty()) return {};
    const auto files = RegistryFontFiles();
    const auto it = files.find(family + " (TrueType)");
    if (it == files.end()) return {};
    std::string file = it->second;
    if (file.size() < 2 || file[1] != ':') file = FontFolder() + file;   // relative to Windows\Fonts
    return file;
}

std::vector<std::string> SystemFontFamilies() {
    std::set<std::string> out;
    for (const auto& kv : RegistryFontFiles()) {
        const std::string& key = kv.first;
        const std::string suffix = " (TrueType)";
        if (key.size() <= suffix.size() || key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        const std::string family = key.substr(0, key.size() - suffix.size());
        const std::string& file = kv.second;
        // ImGui reads TrueType outlines only: skip collections and OpenType (CFF) faces.
        if (file.size() < 4) continue;
        std::string ext = file.substr(file.size() - 4);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext != ".ttf") continue;
        // Skip bold / italic faces that are listed as their own family.
        if (family.find(" Bold") != std::string::npos || family.find(" Italic") != std::string::npos ||
            family.find(" Light") != std::string::npos || family.find(" Semibold") != std::string::npos)
            continue;
        out.insert(family);
    }
    return {out.begin(), out.end()};
}

static bool g_applyLook = false;
void RequestApplyLook() { g_applyLook = true; }
bool TakeApplyLookRequest() {
    const bool r = g_applyLook;
    g_applyLook = false;
    return r;
}


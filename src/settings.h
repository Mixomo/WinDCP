// User settings (language, GUI scale, font scale, UI font), saved in %APPDATA%\WinDCP\settings.ini.
#pragma once

#include <string>
#include <vector>

struct AppSettings {
    int language = -1;            // 0 = English, 1 = Spanish, -1 = follow the system
    int guiScalePct = 100;        // 75 .. 200
    int fontScalePct = 100;       // 70 .. 160
    std::string fontFamily;       // empty = Segoe UI Variable (default)
    int timelineScalePct = 100;   // height of the timeline tracks, 60 .. 250
    bool timelineMagnet = true;  // clips stay together when trimmed or moved
    int timelineHeight = 530;     // height of the timeline dock (unscaled pixels)
    std::string timelineLanes;    // tracks resized by hand: "key=height;..."
    std::string audioDevice;      // player sound output (waveOut name); empty = the Windows default
    int monitorProfile = 0;       // player picture: 0 Rec.709 signal as decoded, 1 sRGB monitor, 2 wide-gamut (P3-D65) monitor
    bool sounds = true;           // a short sound with each notice and when a conversion ends, pauses or fails
    int audioDelayMs = 0;         // player sound later (+) or earlier (-) than the picture, for slow monitors or amplifiers
};

AppSettings& Settings();
void LoadSettings();
void SaveSettings();

// Installed TrueType font families that can be used for the interface text.
std::vector<std::string> SystemFontFamilies();
// Font file (absolute path) for a family name, or empty if it is not a TrueType font.
std::string FontFileForFamily(const std::string& family);

// The UI asks for the fonts and scale to be rebuilt; the render loop applies it between frames.
void RequestApplyLook();
bool TakeApplyLookRequest();

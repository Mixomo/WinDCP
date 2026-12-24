// Windows 11 (Fluent) look for Dear ImGui: system light/dark theme and accent colour, Segoe UI
// Variable + Segoe Fluent Icons, cards, setting rows, toggle switches, navigation items, meters.
#pragma once

#include "imgui.h"

#include <cstdint>
#include <string>

namespace fl {
// The look of everything that floats (dialogs, pop-up boxes, lists, tool windows): a thick, visible frame and room
// inside. Keep one alive only around the Begin call: the window takes the values there.
struct FloatLook {
    FloatLook(float padX, float padY);   // pixels at 100 %
    ~FloatLook();
    FloatLook(const FloatLook&) = delete;
    FloatLook& operator=(const FloatLook&) = delete;
private:
    ImVec2 pad;
    ImVec4 line;
    float window, popup;
};
// A message window with room around its text and buttons; end it with ImGui::EndPopup.
bool BeginDialog(const char* name);
bool BeginPopup(const char* id);   // ImGui::BeginPopup with a margin (end it with ImGui::EndPopup)
// Right after Begin of a window with a close button: it turns red under the pointer, as in Windows.
void RedClose();
void Focus(const std::string& title);   // scrolls to the section or row with this title and lights it up

// Segoe Fluent Icons / MDL2 code points (UTF-8).
#define ICON_RECORD   "\xEE\x9F\x88"   // E7C8
#define ICON_STOP     "\xEE\x9C\x9A"   // E71A
#define ICON_PAUSE    "\xEE\x9D\xA9"   // E769
#define ICON_PLAY     "\xEE\x9D\xA8"   // E768
#define ICON_VIDEO    "\xEE\x9C\x94"   // E714
#define ICON_VOLUME   "\xEE\x9D\xA7"   // E767
#define ICON_MIC      "\xEE\x9C\xA0"   // E720
#define ICON_MUTE     "\xEE\x9D\x8F"   // E74F
#define ICON_SETTINGS "\xEE\x9C\x93"   // E713
#define ICON_KEYBOARD "\xEE\x9D\xA5"   // E765
#define ICON_FOLDER   "\xEE\xA2\xB7"   // E8B7
#define ICON_MONITOR  "\xEE\x9F\xB4"   // E7F4
#define ICON_WINDOW   "\xEE\x9F\x84"   // E7C4 (task view)
#define ICON_CHART    "\xEE\xA7\x99"   // E9D9 (diagnostic)
#define ICON_CHIP     "\xEE\xA5\x90"   // E950 (component)
#define ICON_ADD      "\xEE\x9C\x90"   // E710
#define ICON_DELETE   "\xEE\x9D\x8D"   // E74D
#define ICON_REFRESH  "\xEE\x9C\xAC"   // E72C
#define ICON_MIXER    "\xEE\xA7\xA9"   // E9E9 (equalizer)
#define ICON_APP      "\xEE\x9D\x8C"   // E74C (app)
#define ICON_INFO     "\xEE\xA5\x86"   // E946
#define ICON_WARNING  "\xEE\x9E\xBA"   // E7BA
#define ICON_OPEN     "\xEE\xA2\xA7"   // E8A7 (open in new window)
#define ICON_CAMERA   "\xEE\x9C\xA2"   // E722
#define ICON_MOUSE    "\xEE\xA5\xA2"   // E962
#define ICON_TOOLS    "\xEE\xA4\x8F"   // E90F (repair)
#define ICON_GLOBE    "\xEE\x9D\xB4"   // E774
#define ICON_EDIT     "\xEE\x9C\x8F"   // E70F
#define ICON_CUT      "\xEE\xA3\x86"   // E8C6 (scissors)
#define ICON_COLOR    "\xEE\x9E\x90"   // E790
#define ICON_FONT     "\xEE\xA3\x92"   // E8D2
#define ICON_DOWNLOAD "\xEE\xA2\x96"   // E896
#define ICON_BOLT     "\xEE\xA5\x85"   // E945
#define ICON_CHECK    "\xEE\x9C\xBE"   // E73E (check mark)
#define ICON_SAVE    "\xEE\x9D\x8E"   // E74E
#define ICON_UPLOAD  "\xEE\xA2\x98"   // E898
#define ICON_TIMER   "\xEE\xA4\x96"   // E916 (stopwatch)
#define ICON_HIDE    "\xEE\xB4\x9A"   // ED1A (hide)
#define ICON_SHIELD  "\xEE\xA8\x98"   // EA18 (shield)

struct Theme {
    bool dark = true;
    bool mica = false;           // backdrop shows through (transparent window background)
    ImVec4 accent, accentHover, accentActive, accentText;
    ImVec4 text, textDim, textFaint;
    ImVec4 card, cardBorder, control, controlHover, controlActive, stroke;
    ImVec4 solidBg;              // window background when there is no Mica
    ImVec4 danger, success, warning;
};
extern Theme T;

extern ImFont* fontBody;
extern ImFont* fontSmall;
extern ImFont* fontSubtitle;
extern ImFont* fontTitle;
extern ImFont* fontIconLarge;

// Reads the system theme (apps light/dark) and accent colour. `openRecSkin`: graphite + red
// (always dark) instead of the Windows accent colour.
void LoadSystemTheme(bool openRecSkin = false);
// Fonts and style for a scale (1.0 = 96 DPI at 100 %) and a font size factor (1.0 = default).
// Safe to call again after a DPI / scale / font change.
void Setup(float scale, bool mica, float fontScale = 1.0f);
// Font file for the UI text instead of Segoe UI Variable (empty = default). Call before Setup.
void SetUiFontOverride(const std::string& path);
float Scale();
bool OpenRecSkin();
// Round "REC" logo: graphite disc, light ring, red dot. Drawn at the cursor, `size` pixels wide.
void Logo(float size, bool recording = false, bool paused = false);

// Rounded card that grows to fit its content.
void BeginCard(const char* id);
void EndCard();

// Errors stay written in red under the component they came from (the card last clicked) until ClearErrors().
void ErrorsNewFrame();                     // once per frame, before anything is drawn
void ReportError(const std::string& text);
void LooseErrors();                        // those that came from no card, or from one not on screen
void ClearErrors();
// Section header above a group of cards.
void Section(const char* text);

// Setting row inside a card: icon + title + optional description on the left; returns with the
// cursor placed in the right-hand column (width `controlWidth`, vertically centred). End with EndRow.
// When the row is too narrow for that column beside the text, the control goes under the text.
void BeginRow(const char* icon, const char* title, const char* desc, float controlWidth);
void EndRow();
float RowControlWidth();   // the current row's control column (may be narrower than asked for)
// Small wrapped note under the row's control (warnings and hints that change with the value).
void ControlNote(const ImVec4& color, const char* text);
void RowSeparator();

bool Toggle(const char* id, bool* v);
// Fluent check box: accent-filled rounded square with a small thin check mark.
bool Check(const char* label, bool* v);
bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0));
bool SubtleButton(const char* label, const ImVec2& size = ImVec2(0, 0));
// Page tabs: text tabs with an accent underline on the selected one; wraps to several lines when they do not fit.
bool Tabs(const char* id, int* value, const char* const* labels, int count);
// Drop-down list with a thin chevron (instead of ImGui's filled triangle). Same arguments as ImGui::Combo.
bool Combo(const char* label, int* current, const char* const* items, int count);
// Playback bar in the style of video players: a thin track, the played part in the accent and a round knob.
bool SeekBar(const char* id, float* v, float lo, float hi, float width = 0.0f);
void Brand(float maxWidth, const char* suffix = nullptr);   // the logo: the reel and the wordmark "Win" (accent) "DCP" [suffix]
bool BeginCombo(const char* label, const char* preview);   // closed, a long preview wraps instead of being cut
void ComboChevron();   // draws the chevron on the item just begun with BeginCombo
bool Segmented(const char* id, int* value, const char* const* items, int count, float width = 0);
bool NavItem(const char* icon, const char* label, bool selected);
// Vertical meter: `levels` are linear peaks 0..1 per channel; dB scale -60..0, green/yellow/red.
void VuMeter(const char* id, const float* levels, int channels, const ImVec2& size, const char* const* labels = nullptr);
void HelpMarker(const char* text);

ImU32 Col(const ImVec4& c, float alphaMul = 1.0f);

} // namespace fl

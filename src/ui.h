// Main window: navigation rail, conversion form, progress and log. Fluent look shared with OpenRec.
#pragma once
#include <string>
#include <vector>

namespace ui {
void Draw();          // one frame, called from the render loop
void Shutdown();      // stops a running job before the window closes
bool IsBusy();        // a conversion is running
bool ConfirmClose();  // true: the window may close; false: it has unsaved changes and the question is now on screen
bool QuitApproved();  // that question was answered with leaving
}

namespace ui {
// Opens the window on a given page: "convert", "log" or "settings" (used by --page on the command line).
void SetInitialPage(const char* name);
// Tab of the current page (Convert: source, picture, sound, subtitles, package, reels; Tools: 0..6). --tab on the command line.
void SetInitialTab(int tab);
// Fills the Convert form and starts the conversion as soon as the window opens (--gui-convert <input> <output folder>; used by the tests).
void StartConversionOnLaunch(const char* utf8Input, const char* utf8OutputFolder);
// Fills the form with an input (and optional subtitle file) and opens the floating preview (--gui-preview; used by the tests).
void PreviewOnLaunch(const char* utf8Input, const char* utf8Subtitle);
// Opens a DCP in the player when the window starts (--open-dcp); autoplay and mute are for the tests.
void OpenDcpOnStart(const char* utf8Folder, bool autoplay, bool mute);
// Files dragged onto the converter window.
void DropFiles(const std::vector<std::string>& utf8Paths);
// Layout check: the pages and tabs it visits, the scroll of the current one, and a state that shows every optional field.
int AuditViewCount();
const char* AuditViewName(int view);
void AuditView(int view);
void AuditScroll(float scrollY, float* scrollMax, float* viewHeight);   // scrollY < 0: leave the page alone
void AuditShowEverything();
}

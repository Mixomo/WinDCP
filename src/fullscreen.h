// The player's picture full screen on a chosen monitor: a plain borderless window painted with GDI.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct SubCue;

namespace fullscreen {
struct Monitor { std::string name; int x = 0, y = 0, w = 0, h = 0; };
std::vector<Monitor> Monitors();
int OtherMonitor(const std::vector<Monitor>& m, void* mainWindow);   // one that does not hold the app, or 0
bool Open(const Monitor& m);
void Close();
bool IsOpen();
// The picture (RGBA) and the subtitle cues showing at `frame`; repaints.
void Show(const std::vector<uint8_t>& rgba, int w, int h, const std::vector<SubCue>* cues, int64_t frame);
bool TakePlayPause();   // Space or the play button on the full screen window
// What the controls at the bottom of the screen show: position in 0..1, whether it is playing and the timecode.
void Transport(double position, bool playing, const std::string& timecode, float volume);
int TakeStep();         // frames to move (arrow keys and the step buttons)
double TakeSeek();      // position 0..1 clicked on the line, or -1
float TakeVolume();     // volume 0..1 set on the slider, or -1
}

// Subtitle cues drawn with the font file that goes into the DCP, for the previews on screen.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "dcp_player.h"

// Draws the cues showing at `pos` into a transparent RGBA picture of w x h (straight alpha). `fit` shrinks a line that
// would not fit across. False when the font file cannot be read.
bool RasterSubtitles(const std::wstring& fontPath, const std::vector<SubCue>& cues, int64_t pos, int w, int h, bool fit, std::vector<uint8_t>& rgba);

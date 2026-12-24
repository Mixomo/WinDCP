// Subtitles on screen in the font of the DCP: rasterised from the file and shown as a picture, redrawn only when
// something changes. Included by ui.cpp inside its namespace.

struct SubPicture {
    void* tex = nullptr;
    int w = 0, h = 0;
    std::string key;
    bool ok = false;
};

void DrawFontCues(SubPicture& pic, ImDrawList* dl, ImVec2 p0, ImVec2 p1, int64_t pos, const std::vector<SubCue>& cues, bool fit = false) {
    const int w = (int)(p1.x - p0.x), h = (int)(p1.y - p0.y);
    if (w < 8 || h < 8) return;
    const std::wstring font = S.subFont[0] ? Utf8ToWide(S.subFont) : DefaultSubtitleFont();
    std::string key = WideToUtf8(font) + "|" + std::to_string(w) + "x" + std::to_string(h) + (fit ? "f" : "");
    bool any = false;
    for (const SubCue& c : cues) {
        if (pos < c.in || pos >= c.out) continue;
        any = true;
        if (c.fadeIn > 0 && pos - c.in < c.fadeIn) key += "|i" + std::to_string((pos - c.in) / 40);
        if (c.fadeOut > 0 && c.out - pos < c.fadeOut) key += "|o" + std::to_string((c.out - pos) / 40);
        for (const SubLine& l : c.lines) {
            char b[160];
            std::snprintf(b, sizeof(b), "|%d,%d,%d,%g,%g,%u,%u,%d:", l.size, l.valign, l.halign, l.hpos, l.vpos, l.rgb, l.effectRgb, l.effect);
            key += b + l.text;
        }
    }
    if (!any) return;
    if (key != pic.key) {
        pic.key = key;
        std::vector<uint8_t> rgba;
        pic.ok = RasterSubtitles(font, cues, pos, w, h, fit, rgba);
        if (pic.ok) {
            if (!pic.tex || pic.w != w || pic.h != h) {
                PreviewRelease(pic.tex);
                pic.tex = PlayerTextureCreate(w, h);
                pic.w = w;
                pic.h = h;
            }
            if (pic.tex) PlayerTextureUpdate(pic.tex, rgba.data(), w, h);
        }
    }
    if (pic.ok && pic.tex) dl->AddImage((ImTextureID)(uintptr_t)pic.tex, p0, ImVec2(p0.x + w, p0.y + h));
    else DrawCueOverlay(dl, p0, p1, pos, cues);   // a font that cannot be read: the interface one
}

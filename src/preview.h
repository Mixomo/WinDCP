// Composite preview monitor: one picture rendered through the same GPU pipeline as the DCP,
// then mapped back from DCI XYZ to display RGB so the monitor shows what the projector will show.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct PreviewImage {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;   // w*h*4, opaque
};

// Renders the picture at `seconds` into the DCP container (2K/4K, container 0=Flat 1=Scope 2=Full).
// `durationSeconds` receives the source length.
// `opts` (optional) applies the same scaling, gamma / gamut and grade as the conversion; `filter` is its FFmpeg filter graph.
struct PictureOptions;
bool RenderPreview(const std::string& input, double seconds, bool is4k, int container,
                   PreviewImage& out, double& durationSeconds, std::string& err, const PictureOptions* opts = nullptr,
                   const std::string& filter = std::string());

// Texture upload for the UI (implemented in main.cpp, which owns the Direct3D device).
void* PreviewUpload(const uint8_t* rgba, int w, int h);
void PreviewRelease(void* texture);
// A texture that is rewritten every frame (the DCP player). Release it with PreviewRelease.
void* PlayerTextureCreate(int w, int h);
void PlayerTextureUpdate(void* texture, const uint8_t* rgba, int w, int h);

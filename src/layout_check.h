// Layout check (diagnostics, WINDCP_LAYOUT_CHECK=<folder>): walks every page and tab at several interface scales, text
// sizes, fonts, languages and window sizes, scrolling each one, and reports text or controls cut by the edge of their
// area, and controls without a hover text. Adapted from OpenRec's layout_check.
#pragma once

#include <d3d11.h>
#include <windows.h>

void LayoutCheckInit(HWND hwnd);
bool LayoutCheckActive();
void LayoutCheckBeforeFrame();
void LayoutCheckAfterRender(ID3D11DeviceContext* ctx, ID3D11Texture2D* back);

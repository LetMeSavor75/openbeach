#pragma once

#include "game/ui/font.h"

#include <vector>

namespace obl::ui {

// Registers the bitmap font test driver.
bool RegisterBitmapFontTestDriver();

// Construct the native bitmap font and record its code page.
void* ConstructBitmapFont(void* font, const char* name);
void* ConstructGdiFont(void* font, const char* faceName, int pointSize, unsigned flags);

// Attach a copy of `glyphs` as the font's wide glyph table, or release it; the font keeps no other owner of that memory.
void AttachWideGlyphs(BitmapFont* font, const std::vector<WideGlyph>& glyphs);
void ReleaseWideGlyphs(BitmapFont* font);

} // namespace obl::ui

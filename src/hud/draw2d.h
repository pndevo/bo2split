#pragma once

// Text and rectangles in pixels of the screen, for the pages and lines the mod draws itself.

const char* GameText(const char* key, const char* fallback); // the game's text for a key, in its language
void* UiFont();                                              // the interface's small font, else the dev font
void Draw2DRect(float x, float y, float w, float h, const float* colour);
// size: height of the font's line, y: its top.
void Draw2DText(float x, float y, float size, const char* text, const float* colour, void* font);

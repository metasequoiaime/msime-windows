#pragma once

#include <dwrite.h>
#include <string>
#include <vector>

namespace msimeui
{
const wchar_t *UiFontFamily();
const wchar_t *UiFontFallbackFamily();
void ApplyUiFontFallback(IDWriteFactory *factory, IDWriteTextFormat *format);

// Resolved icon font/codepoint pair. `family` is null when no installed icon
// font can actually render the requested glyph, in which case the caller must
// fall back to plain text instead of drawing tofu.
struct IconGlyph
{
    const wchar_t *family = nullptr;
    wchar_t codepoint = 0;
};

// Picks the first installed icon font that really contains the glyph:
// "Segoe Fluent Icons" (Windows 11) first, then "Segoe MDL2 Assets"
// (Windows 10). `mdl2Codepoint` overrides the codepoint used when probing
// Segoe MDL2 Assets; pass 0 when both fonts share the same codepoint.
IconGlyph ResolveIconGlyph(wchar_t fluentCodepoint, wchar_t mdl2Codepoint = 0);

// Ordered, per-format fallback for missing glyphs, followed by the system mappings.
void ApplyFontFallback(IDWriteFactory *factory, IDWriteTextFormat *format, const std::vector<std::wstring> &families);

void ApplyKeycapFont(IDWriteTextLayout *layout, const std::wstring &text);

// Optional rewrite of the text controls display (labels, buttons, list rows, menus, placeholders), applied
// when the text is laid out; the strings the controls hold are unchanged. Editable text (TextBox content,
// a TextBlock showing a caret) is never rewritten. The product installs it once before building its UI;
// nullptr turns it off. The transform runs on every layout, so it should cache its results.
using DisplayTextTransform = std::wstring (*)(const std::wstring &text);
void SetDisplayTextTransform(DisplayTextTransform transform);
std::wstring DisplayText(const std::wstring &text);
} // namespace msimeui

#pragma once

#include <dwrite.h>
#include <string>
#include <string_view>
#include <vector>

namespace msimeui
{
// Sets the active BCP-47 UI locale (e.g. L"zh-CN", L"zh-TW", L"en-US").
// Used for DirectWrite glyph-variant selection and CJK font fallback preference.
void SetUiLocale(std::wstring_view locale);
const wchar_t *UiLocale();
bool IsTraditionalChineseUiLocale();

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
} // namespace msimeui

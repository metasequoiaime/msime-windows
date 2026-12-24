#include "tests/includes/test_framework.h"

#include "msimeui/Controls.h"
#include "msimeui/DeviceResources.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
class GridHiddenWindow
{
  public:
    GridHiddenWindow()
    {
        REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, L"STATIC", L"Candidate grid test", WS_POPUP, 0, 0, 64, 64,
                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        REQUIRE(hwnd != nullptr);
    }

    ~GridHiddenWindow()
    {
        DestroyWindow(hwnd);
        CoUninitialize();
    }

    HWND hwnd = nullptr;
};

struct Pixels
{
    UINT width = 0;
    UINT height = 0;
    std::vector<uint8_t> bgra;

    int Gray(int x, int y) const
    {
        if (x < 0 || y < 0 || x >= static_cast<int>(width) || y >= static_cast<int>(height))
            return 0;
        const size_t i = (static_cast<size_t>(y) * width + x) * 4;
        return (bgra[i] + bgra[i + 1] + bgra[i + 2]) / 3;
    }
};

template <typename Draw> Pixels RenderTo(ID2D1DeviceContext *dc, UINT width, UINT height, float dpi, Draw &&draw)
{
    const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1Bitmap1> target;
    ComPtr<ID2D1Bitmap1> readback;
    REQUIRE(SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0,
                                       D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, dpi, dpi),
                                       target.GetAddressOf())));
    REQUIRE(SUCCEEDED(dc->CreateBitmap(
        D2D1::SizeU(width, height), nullptr, 0,
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format, dpi, dpi),
        readback.GetAddressOf())));
    ComPtr<ID2D1Image> previous;
    dc->GetTarget(previous.GetAddressOf());
    dc->SetTarget(target.Get());
    dc->SetDpi(dpi, dpi);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0x202020));
    draw();
    REQUIRE(SUCCEEDED(dc->EndDraw()));
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->SetTarget(previous.Get());
    REQUIRE(SUCCEEDED(readback->CopyFromBitmap(nullptr, target.Get(), nullptr)));
    D2D1_MAPPED_RECT mapped{};
    REQUIRE(SUCCEEDED(readback->Map(D2D1_MAP_OPTIONS_READ, &mapped)));
    Pixels pixels{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * height * 4)};
    for (UINT row = 0; row < height; ++row)
    {
        std::copy_n(mapped.bits + static_cast<size_t>(row) * mapped.pitch, width * 4,
                    pixels.bgra.begin() + static_cast<size_t>(row) * width * 4);
    }
    readback->Unmap();
    return pixels;
}

// Ink rows/columns of a device-pixel box, used to find a glyph regardless of where layout put it.
struct Ink
{
    int left = 0;
    int top = 0;
    bool found = false;
};

Ink FindInk(const Pixels &p, int x0, int y0, int x1, int y1)
{
    Ink ink{x1, y1, false};
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (p.Gray(x, y) > 0x60)
            {
                ink.left = (std::min)(ink.left, x);
                ink.top = (std::min)(ink.top, y);
                ink.found = true;
            }
    return ink;
}

// Remove only the known atlas translation, never the measured glyph position. Re-anchoring a
// comparison on the ink itself would hide the whole-pixel jumps this regression test must catch.
void RequireStableInkPosition(Ink ink, int atlasOffset, Ink &reference)
{
    REQUIRE(ink.found);
    ink.left -= atlasOffset;
    ink.top -= atlasOffset;
    if (!reference.found)
        reference = ink;
    REQUIRE(ink.left == reference.left);
    REQUIRE(ink.top == reference.top);
}
} // namespace

// At 125% a CJK glyph is 22.5 px wide, so a candidate that grows by one character moves every later
// candidate by half a pixel; and the composition atlas hands the list a translation that is a whole
// number of pixels expressed in DIPs (x 0.8), which only round-trips approximately. Neither may change
// how a later candidate's text is rasterized: the same text must come out as the same pixels.
TEST_CASE(candidate_text_rasterizes_identically_wherever_it_lands)
{
    GridHiddenWindow window;
    msimeui::DeviceResources resources;
    REQUIRE(resources.EnsureForComposition(window.hwnd));
    ID2D1DeviceContext *dc = resources.GetDeviceContext();
    REQUIRE(dc != nullptr);

    constexpr float kDpi = 120.0f;
    constexpr float kScale = kDpi / 96.0f;
    msimeui::CandidateList::Appearance appearance;
    appearance.fontFamily = L"Segoe UI";
    appearance.fallbackFontFamilies = {L"Noto Sans SC", L"Microsoft YaHei"};
    appearance.fontSize = 18.0f;
    appearance.labelFontSize = 18.0f * 0.72f;
    appearance.annotationFontSize = 18.0f;
    appearance.itemHeight = 18.0f * 1.35f + 6.0f;
    appearance.contentPadBottom = 3.0f;
    appearance.itemGap = 4.0f;
    appearance.labelGap = 3.0f;

    // The probe candidate's text, drawn after a first candidate of varying length, in a list that
    // wraps it to a second row on some lengths.
    const std::wstring probe = L"\u6211\u6211\u6211\u6211";
    std::vector<Pixels> glyphs;
    int worst = 0;
    for (const float availableWidth : {2000.0f, 700.0f})
    {
        for (int firstLength = 6; firstLength <= 13; ++firstLength)
        {
            Ink referencePosition;
            for (const int atlasOffset : {0, 31, 62, 93, 117})
            {
                msimeui::CandidateList list(appearance.itemHeight);
                list.SetAppearance(appearance);
                list.SetOrientation(msimeui::CandidateList::Orientation::Horizontal);
                std::vector<msimeui::CandidateList::Item> items;
                items.push_back({L"1", std::wstring(static_cast<size_t>(firstLength), L'\u6211'), {}, {}, {}});
                items.push_back({L"2", L"\u543e\u95ee\u65e0\u4e3a\u8c13", {}, {}, {}});
                items.push_back({L"3", probe, {}, {}, {}});
                list.SetItems(std::move(items));
                const auto size = list.Measure({availableWidth, 10000.0f});
                const msimeui::RectF bounds{8.0f, 8.0f, size.width, size.height};
                list.Arrange(bounds);
                const auto probeBounds = list.GetItemBounds(2);

                // Same as DeviceResources::BeginDraw: a whole-pixel atlas offset converted to DIPs.
                const float origin = static_cast<float>(atlasOffset) * (96.0f / kDpi);
                const UINT width = static_cast<UINT>(std::ceil((bounds.width + 16.0f) * kScale)) + atlasOffset + 4;
                const UINT height = static_cast<UINT>(std::ceil((bounds.height + 16.0f) * kScale)) + atlasOffset + 4;
                const Pixels pixels = RenderTo(dc, width, height, kDpi, [&]() {
                    dc->SetTransform(D2D1::Matrix3x2F::Translation(origin, origin));
                    list.Render(resources);
                });

                // Box around the probe's text (skip the label at its start), in device pixels.
                const int x0 = static_cast<int>(std::floor((probeBounds.x + 22.0f) * kScale)) + atlasOffset;
                const int y0 = static_cast<int>(std::floor(probeBounds.y * kScale)) + atlasOffset;
                const int x1 = static_cast<int>(std::ceil((probeBounds.x + probeBounds.width) * kScale)) + atlasOffset;
                const int y1 = static_cast<int>(std::ceil((probeBounds.y + probeBounds.height) * kScale)) + atlasOffset;
                const Ink ink = FindInk(pixels, x0, y0, x1, y1);
                RequireStableInkPosition(ink, atlasOffset, referencePosition);
                Pixels glyph{30, 34, std::vector<uint8_t>(30 * 34 * 4)};
                for (int y = 0; y < 34; ++y)
                    for (int x = 0; x < 30; ++x)
                    {
                        const int g = pixels.Gray(ink.left - 2 + x, ink.top - 4 + y);
                        const size_t i = (static_cast<size_t>(y) * 30 + x) * 4;
                        glyph.bgra[i] = glyph.bgra[i + 1] = glyph.bgra[i + 2] = static_cast<uint8_t>(g);
                    }
                // This ink-anchored crop checks rasterization across reflow positions. The separate
                // position assertion above catches whole-pixel jumps for an unchanged layout.
                if (!glyphs.empty())
                {
                    int diff = 0;
                    for (size_t i = 0; i < glyph.bgra.size(); ++i)
                        diff = (std::max)(
                            diff, std::abs(static_cast<int>(glyph.bgra[i]) - static_cast<int>(glyphs.front().bgra[i])));
                    if (diff > 0)
                    {
                        std::printf("probe differs: width=%.0f first=%d offset=%d probe=(%.2f,%.2f) max=%d\n",
                                    availableWidth, firstLength, atlasOffset, probeBounds.x, probeBounds.y, diff);
                    }
                    worst = (std::max)(worst, diff);
                }
                glyphs.push_back(std::move(glyph));
            }
        }
    }
    std::printf("candidate probe worst channel difference %d/255 over %zu renders\n", worst, glyphs.size());
    REQUIRE(worst == 0);
}

// 选中文字色与选中底色都跟着选中项走，不是固定在第一项；两者互不牵连。
// 底色关掉时皮肤的选中文字色（配着底色设计）也不套用。
TEST_CASE(selected_candidate_color_and_fill_follow_selection_independently)
{
    GridHiddenWindow window;
    msimeui::DeviceResources resources;
    REQUIRE(resources.EnsureForComposition(window.hwnd));
    msimeui::CandidateList::Appearance appearance;
    appearance.textColor = appearance.labelColor = D2D1::ColorF(0x0000FF);
    appearance.rowTextSelected = appearance.rowLabelSelected = D2D1::ColorF(0xFF00FF);
    appearance.rowFillSelected = D2D1::ColorF(0x00FF00);
    appearance.showSelectedBar = false;
    msimeui::CandidateList list(32.0f);
    list.SetItems({{L"1", L"First"}, {L"2", L"Second"}});
    struct Case
    {
        bool background;
        size_t selected;
        bool recolor;
    };
    for (const Case c : {Case{false, 0, true}, Case{true, 0, true}, Case{false, 1, true}, Case{true, 1, true},
                         Case{false, 1, false}, Case{true, 1, false}})
    {
        const bool background = c.background;
        const size_t selected = c.selected;
        appearance.firstTextColor = c.recolor ? D2D1::ColorF(0xFF0000) : D2D1::ColorF(0, 0.0f);
        appearance.firstBackground = background;
        list.SetAppearance(appearance);
        list.SetSelectedIndex(selected);
        const auto size = list.Measure({240.0f, 100.0f});
        list.Arrange({0.0f, 0.0f, size.width, size.height});
        const auto pixels = RenderTo(resources.GetDeviceContext(), 240, 100, 96.0f, [&]() { list.Render(resources); });
        for (size_t index = 0; index < 2; ++index)
        {
            const auto bounds = list.GetItemBounds(index);
            REQUIRE(bounds.x >= 0 && bounds.x + bounds.width <= pixels.width);
            REQUIRE(bounds.y >= 0 && bounds.y + bounds.height <= pixels.height);
            unsigned red = 0, green = 0, blue = 0, magenta = 0;
            for (int y = static_cast<int>(std::ceil(bounds.y)); y < bounds.y + bounds.height; ++y)
            {
                for (int x = static_cast<int>(std::ceil(bounds.x)); x < bounds.x + bounds.width; ++x)
                {
                    const auto *bgra = &pixels.bgra[(y * pixels.width + x) * 4];
                    red += bgra[2] > 160 && bgra[0] < 80 && bgra[1] < 80;
                    green += bgra[1] > 160 && bgra[0] < 80 && bgra[2] < 80;
                    blue += bgra[0] > 160 && bgra[1] < 80 && bgra[2] < 80;
                    magenta += bgra[0] > 160 && bgra[2] > 160 && bgra[1] < 80;
                }
            }
            const bool isSelected = index == selected;
            REQUIRE((red > 0) == (isSelected && c.recolor));
            REQUIRE((magenta > 0) == (isSelected && !c.recolor && background));
            REQUIRE((green > 0) == (isSelected && background));
            REQUIRE((blue > 0) == (!isSelected || (!c.recolor && !background)));
        }
    }
}

TEST_CASE(candidate_label_and_preedit_keep_their_position_across_atlas_offsets)
{
    GridHiddenWindow window;
    msimeui::DeviceResources resources;
    REQUIRE(resources.EnsureForComposition(window.hwnd));
    ID2D1DeviceContext *dc = resources.GetDeviceContext();
    REQUIRE(dc != nullptr);

    for (const float dpi : {96.0f, 120.0f, 144.0f, 168.0f, 192.0f})
    {
        const float scale = dpi / 96.0f;
        msimeui::TextBlock preedit(L"wwwww", 18.0f, D2D1::ColorF(0xFFFFFF));
        preedit.SetFontFamily(L"Segoe UI");
        preedit.SetTextLayoutPadding({0.0f, 1.0f, 0.0f, 1.0f});
        preedit.Measure({240.0f, 40.0f});
        preedit.Arrange({8.0f, 8.0f, 240.0f, 40.0f});

        msimeui::CandidateList::Appearance appearance;
        appearance.fontFamily = L"Segoe UI";
        appearance.fontSize = 18.0f;
        appearance.labelFontSize = 18.0f * 0.72f;
        appearance.itemHeight = 18.0f * 1.35f + 6.0f;
        appearance.selectable = false;
        appearance.labelColor = D2D1::ColorF(0xFFFFFF);
        msimeui::CandidateList list(appearance.itemHeight);
        list.SetAppearance(appearance);
        list.SetItems({{L"1", L"candidate", {}, {}, {}}});
        const auto size = list.Measure({240.0f, 100.0f});
        list.Arrange({8.0f, 56.0f, size.width, size.height});
        const auto row = list.GetItemBounds(0);

        Ink referenceLabel;
        Ink referencePreedit;
        for (const int atlasOffset : {0, 31, 62, 93, 117})
        {
            const float origin = static_cast<float>(atlasOffset) * (96.0f / dpi);
            const UINT width = static_cast<UINT>(std::ceil(264.0f * scale)) + atlasOffset;
            const UINT height = static_cast<UINT>(std::ceil(112.0f * scale)) + atlasOffset;
            const Pixels pixels = RenderTo(dc, width, height, dpi, [&]() {
                dc->SetTransform(D2D1::Matrix3x2F::Translation(origin, origin));
                preedit.Render(resources);
                list.Render(resources);
            });

            // Both boxes are anchored to arranged bounds, independently of the rendered ink. The
            // label box stops before the candidate text, so a stable candidate cannot mask a jump in 1.
            const Ink label = FindInk(pixels, static_cast<int>(std::floor(row.x * scale)) + atlasOffset,
                                      static_cast<int>(std::floor(row.y * scale)) + atlasOffset,
                                      static_cast<int>(std::floor((row.x + 22.0f) * scale)) + atlasOffset,
                                      static_cast<int>(std::ceil((row.y + row.height) * scale)) + atlasOffset);
            RequireStableInkPosition(label, atlasOffset, referenceLabel);
            const Ink text = FindInk(
                pixels, static_cast<int>(8.0f * scale) + atlasOffset, static_cast<int>(8.0f * scale) + atlasOffset,
                static_cast<int>(248.0f * scale) + atlasOffset, static_cast<int>(48.0f * scale) + atlasOffset);
            RequireStableInkPosition(text, atlasOffset, referencePreedit);
        }
    }
}

TEST_CASE(candidate_lone_combining_marks_stay_visible_in_any_primary_font)
{
    GridHiddenWindow window;
    msimeui::DeviceResources resources;
    REQUIRE(resources.EnsureForComposition(window.hwnd));
    for (const wchar_t *primary : {L"Consolas", L"Microsoft YaHei"})
    {
        std::vector<std::vector<uint8_t>> images;
        std::vector<int> ink;
        // The first render is the circle alone as Segoe UI draws it, the font the marked ones switch to.
        for (const std::wstring text : {L"\u25CC", L"\u25CC\u0303", L"\u25CC\u0301", L"\u25CC\u0323", L"\u25CC\u20E3"})
        {
            msimeui::CandidateList list(30.0f);
            msimeui::CandidateList::Appearance appearance;
            appearance.fontFamily = images.empty() ? L"Segoe UI" : primary;
            appearance.fontSize = 24.0f;
            appearance.selectable = false;
            list.SetAppearance(appearance);
            list.SetOrientation(msimeui::CandidateList::Orientation::Horizontal);
            list.SetItems({{L"", text, {}, {}, {}}});
            const auto size = list.Measure({1000.0f, 1000.0f});
            list.Arrange({0.0f, 0.0f, size.width, size.height});
            images.push_back(
                RenderTo(resources.GetDeviceContext(), 100, 60, 96.0f, [&]() { list.Render(resources); }).bgra);
            int lit = 0;
            for (size_t i = 0; i < images.back().size(); i += 4)
                lit += images.back()[i] > 0x60;
            ink.push_back(lit);
        }
        for (size_t i = 1; i < ink.size(); ++i)
            REQUIRE(ink[i] > ink[0] + 3);
        REQUIRE(images[1] != images[2]);
        // The enclosing keycap ends in a vertical side; cut off at the advance, only its top and bottom remain.
        int right = -1;
        int column = 0;
        for (int x = 99; x >= 0 && right < 0; --x)
            for (int y = 0; y < 60; ++y)
                if (images.back()[(static_cast<size_t>(y) * 100 + x) * 4] > 0x60)
                {
                    right = x;
                    ++column;
                }
        REQUIRE(column > 8);
    }
}

TEST_CASE(candidate_keycap_draws_as_one_emoji_and_plain_digits_stay_text)
{
    GridHiddenWindow window;
    msimeui::DeviceResources resources;
    REQUIRE(resources.EnsureForComposition(window.hwnd));
    for (const wchar_t *primary : {L"Segoe UI", L"Noto Sans SC"})
        for (const std::wstring text : {L"1\uFE0F\u20E3", L"#\u20E3", L"a*\uFE0F\u20E3b", L"1.", L"#12*"})
        {
            msimeui::CandidateList list(30.0f);
            msimeui::CandidateList::Appearance appearance;
            appearance.fontFamily = primary;
            appearance.fontSize = 24.0f;
            appearance.selectable = false;
            list.SetAppearance(appearance);
            list.SetOrientation(msimeui::CandidateList::Orientation::Horizontal);
            list.SetItems({{L"1", text, {}, {}, {}}});
            const auto size = list.Measure({1000.0f, 1000.0f});
            list.Arrange({0.0f, 0.0f, size.width, size.height});
            const Pixels pixels =
                RenderTo(resources.GetDeviceContext(), 200, 60, 96.0f, [&]() { list.Render(resources); });
            int coloured = 0;
            for (size_t i = 0; i < pixels.bgra.size(); i += 4)
            {
                const uint8_t *p = &pixels.bgra[i];
                const bool saturated = (std::max)({p[0], p[1], p[2]}) - (std::min)({p[0], p[1], p[2]}) > 0x60;
                coloured += saturated;
                REQUIRE((!saturated || static_cast<float>(i / 4 % 200) < size.width));
            }
            REQUIRE((coloured > 100) == (text.find(L'\u20E3') != std::wstring::npos));
        }
}

#include "tests/includes/settings_window_harness.h"
#include "tests/includes/test_framework.h"

#include "settings/native/native_color_picker.h"

#include "msimeui/Layout.h"

#include <cmath>
#include <string>
#include <vector>

using native_settings::ColorField;
using native_settings::ColorPickerPanel;
using native_settings::ColorRgba;

// 外观页取色器。几何按 msime-design 参考稿 `.color-picker` 推出来：浮层 224 宽（含 1px 边框），
// 9px 内边距，饱和度面板 92 高，色相条和不透明度条 10 高，间隔 8，底部一行 26 高；
// 右缘与 36×28 的色块对齐，在色块下方 6px。
namespace
{
constexpr float kPopupWidth = 224.0f;
constexpr float kPopupHeight = 2.0f + 9.0f + 92.0f + 8.0f + 10.0f + 8.0f + 14.0f + 8.0f + 26.0f + 9.0f;

bool Near(float a, float b, float tolerance = 0.51f)
{
    return std::fabs(a - b) <= tolerance;
}

class PickerScene
{
  public:
    PickerScene() : harness(96.0f)
    {
        field = std::make_shared<ColorField>();
        field->SetOnChanged([this](const std::string &css) { emitted.push_back(css); });
        auto root = std::make_shared<msimeui::OverlayPanel>();
        root->AddChildAt(field, 500.0f, 100.0f);
        harness.SetRoot(root);
        field->SetColor({1.0f, 0.0f, 0.0f, 1.0f});
    }

    void Open()
    {
        const msimeui::RectF swatch = field->GetBounds();
        harness.Click(swatch.x + 10.0f, swatch.y + 10.0f);
        REQUIRE(field->IsOpen());
    }

    ColorPickerPanel &Panel()
    {
        return *field->Panel();
    }

    SettingsWindowHarness harness;
    std::shared_ptr<ColorField> field;
    std::vector<std::string> emitted;
};
} // namespace

TEST_CASE(color_text_parses_like_the_design_reference)
{
    ColorRgba color;
    REQUIRE(native_settings::ParseColorText("#1A2B3C", color));
    REQUIRE(color.r == 0x1A && color.g == 0x2B && color.b == 0x3C && color.a == 1.0f);
    REQUIRE(native_settings::ParseColorText(" abc ", color));
    REQUIRE(color.r == 0xAA && color.g == 0xBB && color.b == 0xCC);
    REQUIRE(native_settings::ParseColorText("#ff000080", color));
    REQUIRE(Near(color.a, 128.0f / 255.0f, 0.001f));
    REQUIRE(native_settings::ParseColorText("rgba(10, 20, 30, 0.5)", color));
    REQUIRE(color.r == 10 && color.g == 20 && color.b == 30 && color.a == 0.5f);
    REQUIRE(native_settings::ParseColorText("RGB(1 2 3)", color));
    REQUIRE(color.r == 1 && color.g == 2 && color.b == 3 && color.a == 1.0f);
    REQUIRE(native_settings::ParseColorText("rgb(300, 0, 0 / 40%)", color));
    REQUIRE(color.r == 255 && Near(color.a, 0.4f, 0.001f));
    REQUIRE(!native_settings::ParseColorText("rgba(1,2)", color));
    REQUIRE(!native_settings::ParseColorText("#12345", color));
    REQUIRE(!native_settings::ParseColorText("red", color));

    REQUIRE_EQ(native_settings::FormatColorCss({255, 51, 0, 1.0f}), std::string("#ff3300"));
    REQUIRE_EQ(native_settings::FormatColorCss({255, 51, 0, 0.5f}), std::string("rgba(255,51,0,0.5)"));
    REQUIRE_EQ(native_settings::FormatColorRgba({1, 2, 3, 0.25f}), std::string("rgba(1,2,3,0.25)"));
    REQUIRE_EQ(native_settings::FormatColorRgba({1, 2, 3, 0.0f}), std::string("rgba(1,2,3,0)"));
    REQUIRE_EQ(native_settings::FormatColorRgba({1, 2, 3, 1.0f}), std::string("rgba(1,2,3,1)"));
}

TEST_CASE(color_hsv_round_trips_through_rgb)
{
    for (const ColorRgba &color : std::vector<ColorRgba>{
             {0, 0, 0, 1.0f}, {255, 255, 255, 1.0f}, {255, 0, 0, 1.0f}, {18, 52, 86, 1.0f}, {233, 232, 232, 1.0f}})
    {
        const ColorRgba back = native_settings::ColorFromHsv(native_settings::ColorToHsv(color), 1.0f);
        REQUIRE(back.r == color.r && back.g == color.g && back.b == color.b);
    }
    const auto hsv = native_settings::ColorToHsv({0, 255, 0, 1.0f});
    REQUIRE(Near(hsv.h, 120.0f, 0.01f) && hsv.s == 1.0f && hsv.v == 1.0f);
}

TEST_CASE(color_picker_opens_under_the_swatch_right_aligned)
{
    PickerScene scene;
    scene.Open();
    const msimeui::RectF swatch = scene.field->GetBounds();
    REQUIRE(Near(swatch.width, 36.0f) && Near(swatch.height, 28.0f));
    const msimeui::RectF panel = scene.Panel().GetBounds();
    // 面板在 1px 边框里。
    REQUIRE(Near(panel.width + 2.0f, kPopupWidth));
    REQUIRE(Near(panel.height + 2.0f, kPopupHeight));
    REQUIRE(Near(panel.x + panel.width + 1.0f, swatch.x + swatch.width));
    REQUIRE(Near(panel.y - 1.0f, swatch.y + swatch.height + 6.0f));
    const msimeui::RectF plane = scene.Panel().PlaneRect();
    REQUIRE(Near(plane.x, panel.x + 9.0f) && Near(plane.width, 222.0f - 18.0f) && Near(plane.height, 92.0f));
    // 打开时按色块的颜色：纯红在右上角，HEX 格式。
    REQUIRE(Near(scene.Panel().Hsv().s, 1.0f, 0.001f) && Near(scene.Panel().Hsv().v, 1.0f, 0.001f));
    REQUIRE(scene.Panel().Code()->GetText() == L"#FF0000");

    // 再点色块就关上，不会因为场景先关浮层又被这一下重新打开。
    scene.harness.Click(swatch.x + 10.0f, swatch.y + 10.0f);
    REQUIRE(!scene.field->IsOpen());
    scene.Open();
    // 点浮层外面也关上。
    scene.harness.Click(100.0f, 600.0f);
    REQUIRE(!scene.field->IsOpen());
    REQUIRE(scene.emitted.empty());
}

TEST_CASE(color_picker_drags_preview_live_and_commit_on_release)
{
    PickerScene scene;
    scene.Open();
    const msimeui::RectF plane = scene.Panel().PlaneRect();
    // 按在面板正中：饱和度 0.5、亮度 0.5 的红；拖动中只预览不写配置。
    scene.harness.Press(plane.x + plane.width * 0.5f, plane.y + plane.height * 0.5f);
    REQUIRE(scene.emitted.empty());
    scene.harness.MoveHeld(plane.x + plane.width * 0.25f, plane.y + plane.height * 0.5f);
    REQUIRE(scene.emitted.empty());
    REQUIRE(Near(scene.Panel().Hsv().s, 0.25f, 0.01f));
    REQUIRE(scene.field->Value().r == 128 && scene.field->Value().g == 96);
    scene.harness.Release(plane.x + plane.width * 0.5f, plane.y + plane.height * 0.5f);
    REQUIRE(scene.emitted.size() == 1u);
    REQUIRE_EQ(scene.emitted.back(), std::string("#804040"));
    REQUIRE(scene.Panel().Code()->GetText() == L"#804040");

    // 色相条拉到最右还是红，拉到三分之一处是绿。
    const msimeui::RectF hue = scene.Panel().HueRect();
    scene.harness.Click(hue.x + hue.width / 3.0f, hue.y + hue.height * 0.5f);
    REQUIRE(scene.emitted.size() == 2u);
    REQUIRE_EQ(scene.emitted.back(), std::string("#408040"));

    // 不透明度拉到一半：写成 rgba，读数 50%。
    const msimeui::RectF alpha = scene.Panel().AlphaRect();
    scene.harness.Click(alpha.x + alpha.width * 0.5f, alpha.y + alpha.height * 0.5f);
    REQUIRE(scene.emitted.size() == 3u);
    REQUIRE_EQ(scene.emitted.back(), std::string("rgba(64,128,64,0.5)"));
    REQUIRE(scene.field->IsOpen());
}

TEST_CASE(color_picker_switches_format_without_writing)
{
    PickerScene scene;
    scene.Open();
    const msimeui::RectF rgba = scene.Panel().FormatButtonRect(ColorPickerPanel::Format::Rgba);
    scene.harness.Click(rgba.x + rgba.width * 0.5f, rgba.y + rgba.height * 0.5f);
    REQUIRE(scene.Panel().GetFormat() == ColorPickerPanel::Format::Rgba);
    REQUIRE(scene.Panel().Code()->GetText() == L"rgba(255,0,0,1)");
    const msimeui::RectF hex = scene.Panel().FormatButtonRect(ColorPickerPanel::Format::Hex);
    scene.harness.Click(hex.x + hex.width * 0.5f, hex.y + hex.height * 0.5f);
    REQUIRE(scene.Panel().Code()->GetText() == L"#FF0000");
    REQUIRE(scene.emitted.empty());
    REQUIRE(scene.field->IsOpen());
    // 输入框在格式按钮右边 6px，占满剩下的宽度。
    const msimeui::RectF code = scene.Panel().CodeRect();
    REQUIRE(Near(code.x, rgba.x + rgba.width + 2.0f + 6.0f));
    const msimeui::RectF panel = scene.Panel().GetBounds();
    REQUIRE(Near(code.x + code.width, panel.x + panel.width - 9.0f));
}

TEST_CASE(color_picker_keeps_the_hue_of_a_grey_it_wrote)
{
    PickerScene scene;
    scene.Open();
    const msimeui::RectF hue = scene.Panel().HueRect();
    scene.harness.Click(hue.x + hue.width * 0.5f, hue.y + hue.height * 0.5f);
    REQUIRE(Near(scene.Panel().Hsv().h, 180.0f, 1.0f));
    // 拖到左下角是黑色，没有色相；配置把黑色送回来时浮层的色相不能跳回 0。
    const msimeui::RectF plane = scene.Panel().PlaneRect();
    // 拖出面板也按边缘算。
    scene.harness.Press(plane.x + 10.0f, plane.y + 10.0f);
    scene.harness.MoveHeld(plane.x - 20.0f, plane.y + plane.height + 30.0f);
    scene.harness.Release(plane.x - 20.0f, plane.y + plane.height + 30.0f);
    REQUIRE_EQ(scene.emitted.back(), std::string("#000000"));
    scene.field->SetColor({0.0f, 0.0f, 0.0f, 1.0f});
    REQUIRE(Near(scene.Panel().Hsv().h, 180.0f, 1.0f));
    // 别处改了配置（比如点了跟随主题）才同步过来。
    scene.field->SetColor({0.0f, 0.0f, 1.0f, 1.0f});
    REQUIRE(Near(scene.Panel().Hsv().h, 240.0f, 0.5f));
    REQUIRE(scene.Panel().Code()->GetText() == L"#0000FF");
}

TEST_CASE(color_picker_closes_on_escape)
{
    PickerScene scene;
    scene.Open();
    scene.harness.GiveWindowKeyboardFocus();
    scene.harness.Key(VK_ESCAPE);
    REQUIRE(!scene.field->IsOpen());
}

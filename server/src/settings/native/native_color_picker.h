#pragma once

#include "settings/native/native_settings_controls.h"

#include "msimeui/Controls.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

// 外观页的取色控件：色块按钮加一个自绘的小取色浮层，对照 msime-design 参考稿
// `windows/src/overrides.css` 的 `.color-swatch` / `.color-picker`。浮层自上而下是
// 饱和度与亮度面板、色相条、不透明度条和百分比、HEX/RGBA 切换加颜色值输入框。
namespace native_settings
{
// 8 位通道加 0–1 的不透明度。
struct ColorRgba
{
    int r = 0;
    int g = 0;
    int b = 0;
    float a = 1.0f;
};

struct ColorHsv
{
    float h = 0.0f; // 0–360
    float s = 0.0f; // 0–1
    float v = 0.0f; // 0–1
};

// 与参考稿的 colorParse 一致：#rgb、#rgba、#rrggbb、#rrggbbaa（# 可省），以及
// rgb(r,g,b) / rgba(r,g,b,a)，分隔符可以是逗号或空格，不透明度可以写百分比。
bool ParseColorText(std::string_view text, ColorRgba &color);
// "#rrggbb"，小写。
std::string FormatColorHex(const ColorRgba &color);
// "rgba(r,g,b,a)"，不透明度保留两位小数并去掉末尾的 0。
std::string FormatColorRgba(const ColorRgba &color);
// 写进配置的形式：不透明时 "#rrggbb"，否则 "rgba(...)"。
std::string FormatColorCss(const ColorRgba &color);
ColorHsv ColorToHsv(const ColorRgba &color);
ColorRgba ColorFromHsv(const ColorHsv &hsv, float alpha);
ColorRgba ColorFromD2D(const D2D1_COLOR_F &color);
D2D1_COLOR_F ColorToD2D(const ColorRgba &color);

class ColorPickerPanel;
class ColorPickerPopup;

// `.color-swatch`：36×28 的色块按钮，点一下打开或关上取色浮层。
class ColorField : public msimeui::Visual
{
  public:
    using ChangeHandler = std::function<void(const std::string &css)>;

    ColorField();
    ~ColorField() override;

    // 当前生效的颜色（配置里的值，或 auto 时主题的默认色）。浮层开着时跟着同步，
    // 但拖动中和自己刚提交的那个值不会把浮层拉回去。
    void SetColor(const D2D1_COLOR_F &color);
    // 用户定下一个颜色：拖动松手、切换格式之外的点击、输入框回车或失焦。
    void SetOnChanged(ChangeHandler handler);

    bool IsOpen() const
    {
        return open_;
    }
    void Open();
    void Close();
    // 测试用：浮层里的面板。
    ColorPickerPanel *Panel() const
    {
        return panel_.get();
    }
    const ColorRgba &Value() const
    {
        return value_;
    }

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;
    void Attach(msimeui::Window *window) override;
    bool KeepsPopupsOpenOnClick() const override;
    bool OnMouseDown(const POINT &point, WPARAM keyState) override;
    bool OnMouseUp(const POINT &point, WPARAM keyState) override;
    void OnMouseEnter() override;
    void OnMouseLeave() override;
    HCURSOR GetCursor() const override;

  private:
    friend class ColorPickerPanel;
    // 面板改了颜色：色块跟着变；`commit` 时回调出去。
    void OnPanelChanged(const ColorRgba &color, bool commit);

    std::shared_ptr<ColorPickerPanel> panel_;
    std::shared_ptr<ColorPickerPopup> popup_;
    ChangeHandler onChanged_;
    ColorRgba value_{233, 232, 232, 1.0f};
    // 最近一次回调出去的值：配置回流同一个值时不重置浮层（保住色相）。
    std::string lastEmitted_;
    bool open_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
};

// `.color-picker` 里的内容。宽 222（加上浮层 1px 边框是参考稿的 224），四周 9px 内边距。
class ColorPickerPanel : public msimeui::Visual
{
  public:
    static constexpr float kWidth = 222.0f;
    static constexpr float kPadding = 9.0f;
    static constexpr float kPlaneHeight = 92.0f;
    static constexpr float kBarHeight = 10.0f;
    static constexpr float kGap = 8.0f;
    static constexpr float kFootHeight = 26.0f;

    enum class Format
    {
        Hex,
        Rgba,
    };

    explicit ColorPickerPanel(ColorField *owner);

    // 外部来的颜色（打开时、配置回流时）。灰色、黑色没有色相，沿用当前色相。
    void SetColor(const ColorRgba &color);
    const ColorHsv &Hsv() const
    {
        return hsv_;
    }
    float Alpha() const
    {
        return alpha_;
    }
    Format GetFormat() const
    {
        return format_;
    }
    bool IsDragging() const
    {
        return drag_ != Part::None;
    }
    // 测试用：各部分的位置。
    RectF PlaneRect() const;
    RectF HueRect() const;
    RectF AlphaRect() const;
    RectF FormatButtonRect(Format format) const;
    RectF CodeRect() const;
    const std::shared_ptr<TextField> &Code() const
    {
        return code_;
    }

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;
    void Attach(msimeui::Window *window) override;
    msimeui::Visual *FindVisualAt(const PointF &point) override;
    msimeui::Visual *FindFocusableAt(const PointF &point) override;
    bool IsFocusable() const override;
    bool OnMouseDown(const POINT &point, WPARAM keyState) override;
    bool OnMouseMove(const POINT &point, WPARAM keyState) override;
    bool OnMouseUp(const POINT &point, WPARAM keyState) override;
    void OnMouseLeave() override;
    bool OnKeyDown(WPARAM key, LPARAM lParam) override;
    HCURSOR GetCursor() const override;

  private:
    enum class Part
    {
        None,
        Plane,
        Hue,
        Alpha,
        FormatHex,
        FormatRgba,
    };

    Part HitPart(const PointF &point) const;
    void DragTo(const PointF &point);
    void ApplyHsv(const ColorHsv &hsv, float alpha, bool commit);
    void ApplyText(const std::wstring &text, bool commit);
    void SyncCodeText();
    ColorRgba Current() const;
    std::wstring DraftText() const;
    float FormatButtonWidth(Format format) const;

    void RenderPlane(msimeui::DeviceResources &dr, const RectF &rect);
    void RenderHue(msimeui::DeviceResources &dr, const RectF &rect);
    void RenderAlpha(msimeui::DeviceResources &dr, const RectF &rect);
    void RenderFoot(msimeui::DeviceResources &dr);

    ColorField *owner_ = nullptr;
    std::shared_ptr<TextField> code_;
    ColorHsv hsv_{};
    float alpha_ = 1.0f;
    Format format_ = Format::Hex;
    Part drag_ = Part::None;
    Part pressed_ = Part::None;
    Part hovered_ = Part::None;
};

// 承载面板的浮层：overlay 底色、neutral-faded 边框、8px 圆角、浮层阴影。
class ColorPickerPopup : public msimeui::Popup
{
  public:
    explicit ColorPickerPopup(const std::shared_ptr<ColorPickerPanel> &panel);
    void Render(msimeui::DeviceResources &dr) override;
    bool OnMouseWheel(const POINT &point, short delta, WPARAM keyState) override;
};
} // namespace native_settings

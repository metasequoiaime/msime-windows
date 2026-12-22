#pragma once

#include "settings/native/native_settings_pages.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Widgets shared by the document-style pages (help, about, feedback) and the statistics
// page. They reproduce rules of styles/modules/document-settings.css and stats.css that
// the shared controls do not cover.
namespace native_settings
{
// A `.section` card with its own padding (`.document-hero`, `.about-links`, ...).
class PaddedSection : public Section
{
  public:
    PaddedSection(VisualPtr child, Thickness padding);
    SizeF Measure(const SizeF &availableSize) override;

  private:
    Thickness cssPadding_ = {};
};

// A <button> styled by one of the page rules: `.about-update-button`, `.feedback-action`,
// `.default-ime-button`, `.stats-btn` and friends.
class CssButton : public msimeui::Visual
{
  public:
    enum class Look
    {
        Secondary,    // --button-secondary-bg, --border-color
        Accent,       // .default-ime-primary / .about-dialog-primary: accent-strong -> accent
        StatsPrimary, // .stats-btn.primary: accent -> accent-strong
        StatsDanger,  // .stats-btn.danger
    };
    struct Style
    {
        Look look = Look::Secondary;
        float paddingX = 13.0f;
        float paddingY = 7.0f;
        float radius = 6.0f;
        float fontSize = 12.0f;
        float minWidth = 0.0f;
        // .stats-btn uses --control-border instead of --border-color.
        bool controlBorder = false;
        // transition on background / border (0 = none).
        double transitionMs = 0.0;
        // `:active { transform: translateY(1px) }`.
        bool pressShift = false;
        float disabledOpacity = 0.5f;
        // <Button size="small">: 26px tall, 8px side padding (medium is 28px, 12px).
        bool compact = false;
        // <Button rounded>: fully rounded ends instead of the 4px radius.
        bool rounded = false;
    };

    CssButton(std::wstring text, Style style);
    void SetText(std::wstring text);
    void SetOnClick(std::function<void()> handler);
    void SetDisabled(bool disabled);
    bool IsDisabled() const
    {
        return disabled_;
    }

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;
    bool IsFocusable() const override;
    bool OnMouseDown(const POINT &point, WPARAM keyState) override;
    bool OnMouseUp(const POINT &point, WPARAM keyState) override;
    void OnMouseEnter() override;
    void OnMouseLeave() override;
    HCURSOR GetCursor() const override;

  private:
    std::wstring text_;
    Style style_;
    bool hovered_ = false;
    bool pressed_ = false;
    bool disabled_ = false;
    ColorTransition fill_;
    ColorTransition border_;
    ColorTransition text_color_;
    std::function<void()> onClick_;
};

// `.section-header` holding a title and a `.stats-note`: the title keeps its width, the
// note takes what is left (wrapping) and sits at the right end when it is short.
class TitleNoteRow : public msimeui::Panel
{
  public:
    TitleNoteRow(std::wstring title, std::wstring note);

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;

  private:
    std::shared_ptr<Label> title_;
    std::shared_ptr<Label> note_;
    SizeF titleSize_ = {};
    SizeF noteSize_ = {};
};

// `.network-proxy-server input`: surface-sunken box, 6px radius, padding 10px 12px,
// accent border and a 2px accent ring while focused.
class StyledInput : public msimeui::Container
{
  public:
    StyledInput(std::wstring placeholder, float fontSize);

    void SetText(const std::wstring &text);
    std::wstring GetText() const;
    bool IsFocused() const;
    void SetDisabled(bool disabled);
    void SetInvalid(bool invalid);
    void SetPlaceholder(std::wstring placeholder);
    // `change`: focus left or Enter with an edited value.
    void SetOnCommit(std::function<void(const std::wstring &)> handler);

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;

  private:
    void ApplyAppearance();

    std::shared_ptr<msimeui::TextBox> box_;
    float fontSize_ = 12.0f;
    bool disabled_ = false;
    bool invalid_ = false;
    bool focused_ = false;
    int appliedTheme_ = -1;
    std::wstring committed_;
    std::function<void(const std::wstring &)> onCommit_;
};

// Page root that owns the page's state, so the state lives exactly as long as the page.
// `onFirstAttach` runs once, when the page is actually shown: the indexer builds every page up
// front for the search index, so a builder must not do work the user has not asked for yet.
class OwnerBox : public msimeui::Container
{
  public:
    OwnerBox(VisualPtr child, std::shared_ptr<void> owned, std::function<void()> onFirstAttach = {})
        : msimeui::Container(std::move(child)), owned_(std::move(owned)), onFirstAttach_(std::move(onFirstAttach))
    {
    }

    void Attach(msimeui::Window *window) override
    {
        msimeui::Container::Attach(window);
        if (!onFirstAttach_)
            return;
        // Move the handler out first: it may show or hide things that attach again.
        const auto handler = std::move(onFirstAttach_);
        onFirstAttach_ = nullptr;
        handler();
    }

  private:
    std::shared_ptr<void> owned_;
    std::function<void()> onFirstAttach_;
};

// A thread-affine timer on the settings window that calls `tick` until destroyed.
class UiTimer
{
  public:
    UiTimer(HWND hwnd, UINT intervalMs, std::function<void()> tick);
    ~UiTimer();
    UiTimer(const UiTimer &) = delete;
    UiTimer &operator=(const UiTimer &) = delete;

  private:
    static void CALLBACK Proc(HWND hwnd, UINT message, UINT_PTR id, DWORD time);
    HWND hwnd_ = nullptr;
    std::function<void()> tick_;
};

// Runs `work` on a background thread and `done` back on the window thread. The result
// arrives as a posted BackgroundJobMessage(); the window passes it to
// CompleteBackgroundJob.
void RunInBackground(HWND hwnd, std::function<std::string()> work, std::function<void(const std::string &)> done);
UINT BackgroundJobMessage();
void CompleteBackgroundJob(WPARAM id);

// ---------------------------------------------------------------------------------
// The help / about / feedback pages of the msime-design reference (`.doc-*` in overrides.css).
// ---------------------------------------------------------------------------------

// `.doc-icon-tile` (32px, radius 8, a 16px icon) and the feedback `.feedback-brand` (42px, radius 10,
// a hairline border and a 22px brand mark).
class DocIconTile : public msimeui::Visual
{
  public:
    enum class Ink
    {
        Faded,    // foreground-neutral-faded
        Neutral,  // foreground-neutral
        Fixed,    // `color` as given
        Original, // the drawing's own colors
    };
    struct Look
    {
        float size = 32.0f;
        float radius = 8.0f;
        float iconWidth = 16.0f;
        float iconHeight = 16.0f;
        bool border = false;
        Ink ink = Ink::Faded;
        D2D1_COLOR_F color = {};
    };

    DocIconTile(std::string_view markup, Look look);
    DocIconTile(std::string_view markup) : DocIconTile(markup, Look{})
    {
    }

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;

  private:
    std::string_view markup_;
    Look look_;
};

// One line of a `.doc-card`: an optional leading tile, a body that takes the remaining width, an
// optional trailing control, and optionally the `arrow-up-right` of a link. Rows after the first
// draw the divider over their top edge. A clickable row (`.doc-link-row`, `.doc-resource`) fills on
// hover and takes the click anywhere on it.
class DocRow : public msimeui::Panel
{
  public:
    struct Look
    {
        float paddingX = 20.0f;
        float paddingY = 14.0f;
        float minHeight = 64.0f;
        float gap = 16.0f;
        // align-items: flex-start instead of center.
        bool alignTop = false;
        // border-top in the divider color.
        bool divider = false;
        // The trailing 16px arrow of a link.
        bool arrow = false;
        // `.doc-resource`: its own 8px-rounded box in neutral-faded with a hairline border.
        bool boxed = false;
        // Which corners of the card's clip (radius 9 inside the border) the hover fill follows.
        bool roundTop = false;
        bool roundBottom = false;
    };

    DocRow(VisualPtr leading, VisualPtr body, VisualPtr trailing, Look look);
    void SetOnClick(std::function<void()> handler);

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;
    msimeui::Visual *FindVisualAt(const PointF &point) override;
    bool OnMouseDown(const POINT &point, WPARAM keyState) override;
    bool OnMouseUp(const POINT &point, WPARAM keyState) override;
    void OnMouseEnter() override;
    void OnMouseLeave() override;
    HCURSOR GetCursor() const override;

  private:
    VisualPtr leading_;
    VisualPtr body_;
    VisualPtr trailing_;
    Look look_;
    SizeF leadingSize_ = {};
    SizeF bodySize_ = {};
    SizeF trailingSize_ = {};
    std::function<void()> onClick_;
    bool hovered_ = false;
    bool pressed_ = false;
};

// Wrapping body text with inline `.doc-code` and `.doc-kbd` runs (`Win + Space`).
class DocText : public msimeui::Visual
{
  public:
    enum class Kind
    {
        Plain,
        Code,   // `.doc-code`: Consolas on a faded box
        Kbd,    // `.doc-kbd`: 11px key cap
        KbdSep, // `.doc-kbd-sep`: the 11px `+` with 4px either side
    };
    struct Run
    {
        std::wstring text;
        Kind kind = Kind::Plain;
    };

    DocText(std::vector<Run> runs, float fontSize, float lineHeight, TextRole role);

    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;

  private:
    IDWriteTextLayout *Get(float width);

    std::vector<Run> runs_;
    float fontSize_ = kFontBody;
    float lineHeight_ = 1.6f;
    TextRole role_ = TextRole::Muted;
    std::vector<std::pair<Kind, DWRITE_TEXT_RANGE>> spans_;
    float width_ = -1.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout_;
};

// `.doc-chip`: 22px, 8px padding, 6px radius, 11px faded text on neutral-faded.
class DocChip : public msimeui::Visual
{
  public:
    explicit DocChip(std::wstring text);
    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;

  private:
    std::wstring text_;
};

// `.doc-resource-grid`: `repeat(auto-fit, minmax(220px, 1fr))` with a 10px gap.
class DocGrid : public msimeui::Panel
{
  public:
    DocGrid(float minColumn, float gap);
    DocGrid &Add(VisualPtr child);
    SizeF Measure(const SizeF &availableSize) override;
    void Arrange(const RectF &finalRect) override;
    void Render(msimeui::DeviceResources &dr) override;

  private:
    size_t Columns(float width) const;

    float minColumn_ = 220.0f;
    float gap_ = 10.0f;
    std::vector<float> rowHeights_;
};

// `.doc-card.doc-note`: the card in neutral-faded without the shadow; the child brings its padding.
class DocNoteCard : public msimeui::Container
{
  public:
    explicit DocNoteCard(VisualPtr child);
    SizeF Measure(const SizeF &availableSize) override;
    void Render(msimeui::DeviceResources &dr) override;
};

// `.doc-hero-body`: caption-1 bold faded eyebrow (0.08em tracking), featured-5 bold title, and the
// body-2 faded text at `lineHeight` (0 = normal). The title enters the search index.
std::shared_ptr<Column> MakeDocHeroBody(const std::wstring &eyebrow, const std::wstring &title,
                                        const std::wstring &text, float lineHeight = 0.0f);

// Text styles of the document pages.
TextStyle DocStyle(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, float lineHeight = 0.0f,
                   bool wrap = false);
TextStyle MonoStyle(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL);
// Label whose color follows the palette through `color`.
std::shared_ptr<Label> MakeLabel(std::wstring text, TextStyle style, TextRole role);
} // namespace native_settings

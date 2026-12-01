#include "settings/native/native_settings_pages.h"
#include "msime_i18n/i18n.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <algorithm>
#include <map>
#include <regex>

// partials/shortcut.html + modules/shortcut.ts + modules/shortcut-recorder.ts +
// styles/modules/shortcut.css
namespace native_settings
{
namespace
{
TextStyle Font(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, float lineHeight = 0.0f,
               bool wrap = false)
{
    TextStyle style;
    style.size = size;
    style.weight = weight;
    style.lineHeight = lineHeight;
    style.wrap = wrap;
    return style;
}

// `.section.shortcut-section { padding: 0; overflow: hidden }`: the card without the
// standard 20px 24px padding; rows draw edge to edge.
class FlatSection : public msimeui::Container
{
  public:
    explicit FlatSection(VisualPtr child) : msimeui::Container(std::move(child))
    {
        SetMargin({0.0f, 0.0f, 0.0f, 18.0f});
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float border = CssBorder();
        padding_ = {border, border, border, border};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        constexpr float kRadius = 8.0f;
        msimeui::ShadowPass passes[2] = {};
        for (int i = 0; i < p.cardShadowCount; ++i)
            passes[i] = {p.cardShadow[i].sigma, p.cardShadow[i].alpha, 0.0f, p.cardShadow[i].offsetY};
        shadow_.Render(dr.GetRenderTarget(), bounds_, kRadius, passes, static_cast<size_t>(p.cardShadowCount));
        FillRounded(dr, bounds_, kRadius, Over(p.cardBg, p.chromeBg));
        msimeui::Container::Render(dr);
        // The border paints over the rows' top borders at the card edge.
        StrokeRounded(dr, bounds_, kRadius, p.border, 1.0f);
    }

  private:
    msimeui::ShadowCache shadow_;
};

// A block with a 1px top border in --border-color (`.shortcut-list`, `.shortcut-row + .shortcut-row`).
class TopRule : public msimeui::Container
{
  public:
    explicit TopRule(VisualPtr child, bool rule = true) : msimeui::Container(std::move(child)), rule_(rule)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, rule_ ? CssBorder() : 0.0f, 0.0f, 0.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (rule_)
            FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().border);
        msimeui::Container::Render(dr);
    }

  private:
    bool rule_ = true;
};

// `.shortcut-row`: label on the left, keys or an editor on the right, `gap: 24px`,
// `padding: 10px 22px`, `min-height: 56px`. Both sides start at their max-content
// width and shrink in proportion to it when they do not fit (flex-shrink: 1); the
// editor does not shrink (`flex-shrink: 0`).
class ShortcutRow : public msimeui::Panel
{
  public:
    ShortcutRow(VisualPtr left, VisualPtr right, bool rightShrinks)
        : left_(left), right_(right), rightShrinks_(rightShrinks)
    {
        AddChild(left_);
        AddChild(right_);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float inner = std::max(availableSize.width - 44.0f, 0.0f);
        const float leftMax = left_->MeasureInLayout({inner, availableSize.height}).width;
        const float rightMax = right_->MeasureInLayout({inner, availableSize.height}).width;
        float leftWidth = leftMax;
        float rightWidth = rightMax;
        const float overflow = leftMax + rightMax + kGap - inner;
        if (overflow > 0.0f)
        {
            if (rightShrinks_ && leftMax + rightMax > 0.0f)
            {
                leftWidth = leftMax - overflow * leftMax / (leftMax + rightMax);
                rightWidth = rightMax - overflow * rightMax / (leftMax + rightMax);
            }
            else
            {
                leftWidth = std::max(inner - rightMax - kGap, 0.0f);
            }
        }
        leftSize_ = left_->MeasureInLayout({std::max(leftWidth, 0.0f), availableSize.height});
        rightSize_ = right_->MeasureInLayout({std::max(rightWidth, 0.0f), availableSize.height});
        leftSize_.width = std::max(leftWidth, 0.0f);
        rightSize_.width = std::max(rightWidth, 0.0f);
        // min-height: 56px is the border box, which includes the 1px top border the row
        // gets after the first one (TopRule draws it outside this visual).
        const float minHeight = 56.0f - (topBorder_ ? CssBorder() : 0.0f);
        return {availableSize.width, std::max(minHeight, std::max(leftSize_.height, rightSize_.height) + 20.0f)};
    }

    void SetTopBorder(bool topBorder)
    {
        topBorder_ = topBorder;
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float centerY = finalRect.y + finalRect.height * 0.5f;
        left_->ArrangeInLayout(
            {finalRect.x + 22.0f, centerY - leftSize_.height * 0.5f, leftSize_.width, leftSize_.height});
        right_->ArrangeInLayout({finalRect.x + finalRect.width - 22.0f - rightSize_.width,
                                 centerY - rightSize_.height * 0.5f, rightSize_.width, rightSize_.height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        left_->Render(dr);
        right_->Render(dr);
    }

  private:
    static constexpr float kGap = 24.0f;
    VisualPtr left_;
    VisualPtr right_;
    bool rightShrinks_ = true;
    bool topBorder_ = false;
    SizeF leftSize_ = {};
    SizeF rightSize_ = {};
};

// A `.shortcut-row` in a list; rows after the first carry the 1px top border.
VisualPtr RuledRow(VisualPtr left, VisualPtr right, bool rightShrinks, bool rule)
{
    auto row = std::make_shared<ShortcutRow>(std::move(left), std::move(right), rightShrinks);
    row->SetTopBorder(rule);
    return std::make_shared<TopRule>(row, rule);
}

// <kbd> in `.shortcut-keys`: 12px/1.25 Segoe UI Variable, padding 4px 8px, 1px border
// with a darker bottom, 5px radius, `box-shadow: 0 1px 0 var(--kbd-shadow)`.
class Kbd : public msimeui::Visual
{
  public:
    explicit Kbd(std::wstring text) : text_(std::move(text))
    {
    }

    SizeF Measure(const SizeF &) override
    {
        const float border = CssBorder();
        return {std::max(28.0f, MeasureTextWidth(text_, Style()) + 16.0f + border * 2.0f),
                15.0f + 8.0f + border * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const float border = CssBorder();
        const RectF box = bounds_;
        FillRounded(dr, {box.x, box.y + 1.0f, box.width, box.height}, 5.0f, p.kbdShadow);
        FillRounded(dr, box, 5.0f, p.kbdBorderBottom);
        FillRounded(dr, {box.x, box.y, box.width, box.height - border}, 5.0f, p.kbdBorder);
        FillRounded(dr, {box.x + border, box.y + border, box.width - border * 2.0f, box.height - border * 2.0f},
                    5.0f - border, p.kbdBg);
        DrawTextInRect(dr, text_, Style(), box, p.kbdText, true);
    }

  private:
    static TextStyle Style()
    {
        static const std::wstring family = IsFontInstalled(L"Segoe UI Variable")        ? L"Segoe UI Variable"
                                           : IsFontInstalled(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text"
                                                                                        : L"Segoe UI";
        TextStyle style = Font(12.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.25f);
        style.family = family;
        return style;
    }

    std::wstring text_;
};

// `.shortcut-keys`: caps and separators, `gap: 5px`, right-aligned, wrapping. Tokens
// starting with '|' are <i> separators, with '~' <em> ones (3px side margins, muted).
VisualPtr Keys(std::initializer_list<const wchar_t *> tokens)
{
    auto row = std::make_shared<Row>(5.0f);
    row->SetWrap(true, 5.0f);
    row->SetJustify(Row::Justify::End);
    for (const wchar_t *token : tokens)
    {
        if (token[0] == L'|' || token[0] == L'~')
        {
            const bool em = token[0] == L'~';
            auto label = std::make_shared<Label>(token + 1, Font(11.0f), em ? TextRole::Muted : TextRole::Subtle);
            if (em)
                label->SetMargin({3.0f, 0.0f, 3.0f, 0.0f});
            row->Add(label);
        }
        else
        {
            row->Add(std::make_shared<Kbd>(token));
        }
    }
    return row;
}

// A shortcut's name; indexed for search like MakeTitle.
std::shared_ptr<Label> RowLabel(std::wstring text, TextRole role = TextRole::Primary)
{
    auto label = std::make_shared<Label>(text, Font(kFontBody, DWRITE_FONT_WEIGHT_NORMAL, 0.0f, true), role);
    IndexSettingTitle(label, std::move(text));
    return label;
}

// `.shortcut-section-heading`: title + description, optional badge, `padding: 18px 22px`.
VisualPtr Heading(std::wstring title, std::wstring description, VisualPtr badge = nullptr)
{
    auto row = std::make_shared<Row>(16.0f);
    row->SetPadding({22.0f, 18.0f, 22.0f, 18.0f});
    row->SetJustify(Row::Justify::SpaceBetween);
    auto text = std::make_shared<Column>(0.0f);
    if (!title.empty())
        text->Add(MakeTitle(title, description));
    if (!description.empty())
    {
        auto desc = MakeDescription(std::move(description));
        if (text->GetBounds().width == 0.0f && title.empty())
            desc->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        text->Add(desc);
    }
    row->Add(text, 1.0f);
    if (badge)
        row->Add(badge);
    return row;
}

// `.shortcut-badge`
class Badge : public msimeui::Visual
{
  public:
    explicit Badge(std::wstring text) : text_(std::move(text))
    {
    }

    SizeF Measure(const SizeF &) override
    {
        const float border = CssBorder();
        return {MeasureTextWidth(text_, Font(11.0f)) + 18.0f + border * 2.0f,
                LineHeight(Font(11.0f)) + 6.0f + border * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, bounds_.height * 0.5f, p.accentSoft);
        StrokeRounded(dr, bounds_, bounds_.height * 0.5f, p.accentSoftBorder, 1.0f);
        DrawTextInRect(dr, text_, Font(11.0f), bounds_, p.accentStrong, true);
    }

  private:
    std::wstring text_;
};

// `.shortcut-section .content-page-option`: margin-top 8px, padding 0 24px 4px.
VisualPtr Options(const std::vector<VisualPtr> &checks)
{
    auto column = std::make_shared<Column>(0.0f);
    column->SetPadding({24.0f, 0.0f, 24.0f, 4.0f});
    column->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
    for (size_t i = 0; i < checks.size(); ++i)
    {
        if (i > 0)
            column->Add(std::make_shared<Divider>(Divider::Kind::Option));
        column->Add(checks[i]);
    }
    return column;
}

// `.shortcut-system-guide`: an ordered list of steps in a subtle box.
class SystemGuide : public msimeui::Container
{
  public:
    SystemGuide()
    {
        auto column = std::make_shared<Column>(0.0f);
        auto title = std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_f7573da9),
                                             Font(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1.7f, true));
        title->SetMargin({0.0f, 0.0f, 0.0f, 4.0f});
        IndexSettingTitle(title, msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_f7573da9));
        column->Add(title);
        column->Add(std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_986e48d8),
                                            Body(), TextRole::Secondary));
        const wchar_t *steps[] = {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_aa8d69a7),
                                  msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_167f2ad7),
                                  msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_95878a05),
                                  msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_309b00ca)};
        auto list = std::make_shared<Column>(0.0f);
        // ol { margin: 9px 0 8px; padding-left: 22px }, li + li { margin-top: 3px }
        list->SetMargin({0.0f, 9.0f, 0.0f, 8.0f});
        for (size_t i = 0; i < std::size(steps); ++i)
        {
            auto item = std::make_shared<ListItem>(static_cast<int>(i + 1), steps[i]);
            if (i > 0)
                item->SetMargin({0.0f, 3.0f, 0.0f, 0.0f});
            list->Add(item);
        }
        column->Add(list);
        column->Add(std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_4778e2a9),
                                            Body(), TextRole::Muted));
        SetChild(column);
        // margin: 16px 22px 20px
        SetMargin({22.0f, 16.0f, 22.0f, 20.0f});
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        // padding: 16px 18px inside the 1px border
        const float border = CssBorder();
        padding_ = {18.0f + border, 16.0f + border, 18.0f + border, 16.0f + border};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 8.0f, p.surfaceSubtle);
        StrokeRounded(dr, bounds_, 8.0f, p.border, 1.0f);
        msimeui::Container::Render(dr);
    }

  private:
    static TextStyle Body()
    {
        return Font(12.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.7f, true);
    }

    // <li> with its "N." marker hanging in the list's 22px left padding.
    class ListItem : public msimeui::Visual
    {
      public:
        ListItem(int number, std::wstring text) : marker_(std::to_wstring(number) + L".")
        {
            text_.Set(std::move(text), Body());
        }

        SizeF Measure(const SizeF &availableSize) override
        {
            const SizeF text = text_.Measure(std::max(availableSize.width - 22.0f, 1.0f));
            return {availableSize.width, text.height};
        }

        void Arrange(const RectF &finalRect) override
        {
            bounds_ = finalRect;
        }

        void Render(msimeui::DeviceResources &dr) override
        {
            const D2D1_COLOR_F color = CurrentPalette().textSecondary;
            const float textX = bounds_.x + 22.0f;
            // The marker ends a space before the text.
            TextStyle marker = Body();
            marker.wrap = false;
            const float markerWidth = MeasureTextWidth(marker_ + L" ", marker);
            TextLayout layout;
            layout.Set(marker_, marker);
            layout.Draw(dr, {textX - markerWidth, bounds_.y}, color, 1000.0f);
            text_.Draw(dr, {textX, bounds_.y}, color, bounds_.width - 22.0f);
        }

      private:
        std::wstring marker_;
        TextLayout text_;
    };
};

// ---------------------------------------------------------------------------------
// Input-state shortcut editors (shortcut-recorder.ts)
// ---------------------------------------------------------------------------------
struct ShortcutAction
{
    std::string key;
    std::wstring label;
    std::string editor;
    std::string defaultBinding;
    std::string binding;
    std::wstring problem;
};

struct ShortcutRule
{
    std::string binding;
    std::wstring label;
};

struct ShortcutKey
{
    std::string code;
    int vk = 0;
    std::wstring label;
};

struct ShortcutMetadata
{
    std::vector<ShortcutAction> actions;
    std::vector<ShortcutRule> reserved;
    std::vector<ShortcutRule> warnings;
    std::vector<ShortcutKey> keys;
    std::string raw;
};

class ShortcutEditor;

struct RecorderState
{
    SettingsModel *model = nullptr;
    bool hasMetadata = false;
    ShortcutMetadata metadata;
    std::vector<ShortcutEditor *> editors;
    ShortcutEditor *active = nullptr;
    bool saving = false;
    UINT_PTR timer = 0;

    const ShortcutAction *Action(const std::string &key) const
    {
        for (const auto &action : metadata.actions)
        {
            if (action.key == key)
                return &action;
        }
        return nullptr;
    }

    std::wstring Format(const std::string &binding) const
    {
        if (binding.empty())
            return msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_3bf179d8);
        std::wstring result;
        size_t start = 0;
        while (start <= binding.size())
        {
            const size_t plus = binding.find('+', start);
            std::string part = binding.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
            std::wstring label;
            for (const auto &key : metadata.keys)
            {
                if (key.code == part)
                {
                    label = key.label;
                    break;
                }
            }
            if (label.empty())
            {
                if (part.rfind("Key", 0) == 0)
                    part = part.substr(3);
                else if (part.rfind("Digit", 0) == 0)
                    part = part.substr(5);
                label = Widen(part);
            }
            if (!result.empty())
                result += L" + ";
            result += label;
            if (plus == std::string::npos)
                break;
            start = plus + 1;
        }
        return result;
    }

    std::wstring Conflict(const ShortcutAction &action, const std::string &binding) const
    {
        if (binding.empty())
            return {};
        for (const auto &rule : metadata.reserved)
        {
            if (rule.binding == binding)
                return rule.label;
        }
        for (const auto &other : metadata.actions)
        {
            if (other.key != action.key && other.binding == binding)
                return other.label;
        }
        return {};
    }

    void EndSaving();
    void RenderAll();
};

RecorderState &Recorder()
{
    static RecorderState state;
    return state;
}

void CALLBACK SaveTimeout(HWND, UINT, UINT_PTR id, DWORD);

// `.shortcut-actions button`: padding 6px 10px, 1px border, 6px radius, --control-bg,
// 12px text inherited from `.shortcut-editor` (`font: inherit`, page font).
class ActionButton : public msimeui::Visual
{
  public:
    explicit ActionButton(std::wstring text) : text_(std::move(text))
    {
    }

    void SetText(std::wstring text)
    {
        if (text == text_)
            return;
        text_ = std::move(text);
        InvalidateMeasure();
        InvalidateVisual();
    }

    void SetDisabled(bool disabled)
    {
        disabled_ = disabled;
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    SizeF Measure(const SizeF &) override
    {
        const float border = CssBorder();
        return {MeasureTextWidth(text_, Style()) + 20.0f + border * 2.0f, LineHeight(Style()) + 12.0f + border * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 6.0f, p.controlBg);
        StrokeRounded(dr, bounds_, 6.0f, p.border, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, p.text, true);
    }

    bool IsFocusable() const override
    {
        return !disabled_;
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = !disabled_ && window_ && HitTest(window_->ClientPixelsToDips(point));
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        const bool clicked = pressed_ && window_ && HitTest(window_->ClientPixelsToDips(point));
        pressed_ = false;
        if (clicked && onClick_ && !disabled_)
        {
            // A handler may tear down the visual that owns onClick_ while it runs.
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, disabled_ ? IDC_ARROW : IDC_HAND);
    }

    static TextStyle Style()
    {
        return Font(kFontCaption);
    }

  protected:
    std::wstring text_;
    bool disabled_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// The binding button: click to record, then press the chord.
class RecordButton : public ActionButton
{
  public:
    explicit RecordButton(std::wstring text) : ActionButton(std::move(text))
    {
    }

    void SetOnKey(std::function<bool(WPARAM, LPARAM)> handler)
    {
        onKey_ = std::move(handler);
    }

    void SetOnBlur(std::function<void()> handler)
    {
        onBlur_ = std::move(handler);
    }

    bool OnKeyDown(WPARAM key, LPARAM lParam) override
    {
        if (!onKey_)
            return false;
        // The handler may rebuild the editor list and destroy this button.
        const auto handler = onKey_;
        return handler(key, lParam);
    }

    void OnFocusChanged(bool focused) override
    {
        if (!focused && onBlur_)
        {
            const auto handler = onBlur_;
            handler();
        }
    }

  private:
    std::function<bool(WPARAM, LPARAM)> onKey_;
    std::function<void()> onBlur_;
};

// `.shortcut-editor`: the three buttons, the status line and the confirmation buttons.
class ShortcutEditor : public msimeui::Container
{
  public:
    ShortcutEditor(std::string editorId, std::wstring initialBinding) : editorId_(std::move(editorId))
    {
        record_ = std::make_shared<RecordButton>(std::move(initialBinding));
        clear_ = std::make_shared<ActionButton>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_84fcd70d));
        reset_ = std::make_shared<ActionButton>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_a191935b));
        confirm_ =
            std::make_shared<ActionButton>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_f2c311b9));
        cancel_ = std::make_shared<ActionButton>(msime::i18n::trw(msime::i18n::StringId::common_cancel));
        for (ActionButton *button : {static_cast<ActionButton *>(record_.get()), clear_.get(), reset_.get()})
            button->SetDisabled(true);

        auto actions = std::make_shared<Row>(6.0f);
        actions->SetWrap(true, 6.0f);
        actions->SetAlign(Row::Align::Start);
        actions->Add(record_);
        actions->Add(clear_);
        actions->Add(reset_);
        status_ =
            std::make_shared<Label>(L"", Font(kFontCaption, DWRITE_FONT_WEIGHT_NORMAL, 0.0f, true), TextRole::Muted);
        statusBox_ = std::make_shared<Hideable>(status_, false);
        auto confirmation = std::make_shared<Row>(6.0f);
        confirmation->SetWrap(true, 6.0f);
        confirmation->SetAlign(Row::Align::Start);
        confirmation->Add(confirm_);
        confirmation->Add(cancel_);
        confirmationBox_ = std::make_shared<Hideable>(confirmation, false);
        auto column = std::make_shared<Column>(0.0f);
        column->Add(actions);
        column->Add(statusBox_);
        column->Add(confirmationBox_);
        actions_ = actions;
        SetChild(column);

        record_->SetOnClick([this]() { OnRecordClick(); });
        record_->SetOnBlur([this]() {
            if (recording_)
                Finish();
        });
        record_->SetOnKey([this](WPARAM key, LPARAM lParam) { return OnKey(key, lParam); });
        confirm_->SetOnClick([this]() {
            if (pending_)
                Save(*pending_, true);
        });
        cancel_->SetOnClick([this]() { Finish(); });
        clear_->SetOnClick([this]() { Save(std::string()); });
        reset_->SetOnClick([this]() {
            if (const ShortcutAction *action = Action())
                Save(action->defaultBinding);
        });
    }

    const std::string &EditorId() const
    {
        return editorId_;
    }

    // max-content: the buttons or the status text, whichever is wider (flex-shrink: 0).
    SizeF Measure(const SizeF &availableSize) override
    {
        const SizeF buttons = actions_->MeasureInLayout({100000.0f, availableSize.height});
        float width = buttons.width;
        if (statusBox_->IsVisible())
            width = std::max(width, MeasureTextWidth(status_->GetText(), Font(kFontCaption)));
        width = std::min(width, availableSize.width);
        const SizeF size = GetChildSize(width, availableSize.height);
        return {width, size.height};
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        msimeui::Container::Render(dr);
    }

    void Finish(const std::wstring &message = {})
    {
        RecorderState &state = Recorder();
        pending_.reset();
        if (state.active == this)
            state.active = nullptr;
        confirmationBox_->SetVisible(false);
        recording_ = false;
        Render();
        SetStatus(message);
    }

    void Render()
    {
        RecorderState &state = Recorder();
        if (const ShortcutAction *action = Action(); action && !recording_)
            record_->SetText(state.Format(action->binding));
        const bool disabled = state.saving || !state.hasMetadata;
        for (ActionButton *button : {static_cast<ActionButton *>(record_.get()), clear_.get(), reset_.get()})
            button->SetDisabled(disabled);
        InvalidateVisual();
    }

  private:
    SizeF GetChildSize(float width, float height)
    {
        return child_ ? child_->MeasureInLayout({width, height}) : SizeF{};
    }

    const ShortcutAction *Action() const
    {
        const RecorderState &state = Recorder();
        for (const auto &action : state.metadata.actions)
        {
            if (action.editor == editorId_)
                return &action;
        }
        return nullptr;
    }

    void SetStatus(const std::wstring &message)
    {
        status_->SetText(message);
        statusBox_->SetVisible(!message.empty());
        InvalidateMeasure();
    }

    void OnRecordClick()
    {
        RecorderState &state = Recorder();
        if (state.saving || !state.hasMetadata)
            return;
        if (recording_)
        {
            Finish();
            return;
        }
        if (state.active && state.active != this)
            state.active->Finish();
        Finish();
        state.active = this;
        recording_ = true;
        record_->SetText(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_f25cab99));
        SetStatus(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_685c34be));
    }

    // KeyboardEvent.code for the key, like eventCode(): '' for keys that never bind.
    std::string Code(WPARAM vk, LPARAM lParam) const
    {
        const bool extended = (lParam & (1 << 24)) != 0;
        if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN)
            return "Modifier";
        if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE)
            return {};
        if (vk == VK_RETURN && extended)
            return {};
        if (vk >= 'A' && vk <= 'Z')
            return std::string("Key") + static_cast<char>(vk);
        if (vk >= '0' && vk <= '9')
            return std::string("Digit") + static_cast<char>(vk);
        if (vk >= VK_F1 && vk <= VK_F12)
            return "F" + std::to_string(vk - VK_F1 + 1);
        for (const auto &key : Recorder().metadata.keys)
        {
            if (key.vk == static_cast<int>(vk))
                return key.code;
        }
        if (vk == VK_TAB)
            return "Tab";
        if (vk == VK_ESCAPE)
            return "Escape";
        return {};
    }

    bool OnKey(WPARAM vk, LPARAM lParam)
    {
        const std::string code = Code(vk, lParam);
        if (pending_ && code == "Escape")
        {
            Finish();
            return true;
        }
        if (!recording_)
            return false;
        if (code == "Tab")
        {
            // Tab leaves the button, which ends the recording.
            Finish();
            return false;
        }
        if (code == "Escape")
        {
            Finish();
            return true;
        }
        const bool repeat = (lParam & (1 << 30)) != 0;
        if (repeat || code == "Modifier")
            return true;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool meta = (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0;
        static const std::regex simple("^(Key[A-Z]|Digit[0-9]|F([1-9]|1[0-2]))$");
        bool named = false;
        for (const auto &key : Recorder().metadata.keys)
            named = named || key.code == code;
        if (meta || !ctrl || alt || code.empty() || (!std::regex_match(code, simple) && !named))
        {
            SetStatus(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_de8a92e7));
            return true;
        }
        Save(std::string("Ctrl+") + (shift ? "Shift+" : "") + code);
        return true;
    }

    void Save(const std::string &binding, bool confirmed = false)
    {
        RecorderState &state = Recorder();
        if (state.saving)
            return;
        const ShortcutAction *action = Action();
        if (!action)
            return;
        if (state.active && state.active != this)
            state.active->Finish();
        const std::wstring owner = state.Conflict(*action, binding);
        if (!owner.empty())
        {
            pending_.reset();
            confirmationBox_->SetVisible(false);
            SetStatus(state.Format(binding) +
                      std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_33f90747)) + owner +
                      L"。");
            return;
        }
        std::wstring warning;
        for (const auto &rule : state.metadata.warnings)
        {
            if (rule.binding == binding)
                warning = rule.label;
        }
        if (!warning.empty() && !confirmed)
        {
            Finish(state.Format(binding) +
                   std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_f6328d76)) + warning +
                   std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_4f6fa097)));
            pending_ = binding;
            state.active = this;
            confirmationBox_->SetVisible(true);
            return;
        }
        const std::string key = action->key;
        Finish(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_9ca32f98));
        state.saving = true;
        // The host echoes a snapshot after every write; without one, give the editors back.
        state.timer = SetTimer(nullptr, 0, 5000, &SaveTimeout);
        state.RenderAll();
        // Not SettingsModel::Update: its local write would echo straight back as if it
        // were the host's snapshot and end the save at once.
        state.model->Post("configUpdate", Json{{"path", "keybindings." + key}, {"value", binding}});
    }

    std::string editorId_;
    std::shared_ptr<RecordButton> record_;
    std::shared_ptr<ActionButton> clear_;
    std::shared_ptr<ActionButton> reset_;
    std::shared_ptr<ActionButton> confirm_;
    std::shared_ptr<ActionButton> cancel_;
    std::shared_ptr<Row> actions_;
    std::shared_ptr<Label> status_;
    std::shared_ptr<Hideable> statusBox_;
    std::shared_ptr<Hideable> confirmationBox_;
    std::optional<std::string> pending_;
    bool recording_ = false;
};

void RecorderState::EndSaving()
{
    saving = false;
    if (timer)
        KillTimer(nullptr, timer);
    timer = 0;
}

void RecorderState::RenderAll()
{
    for (ShortcutEditor *editor : editors)
        editor->Render();
}

void CALLBACK SaveTimeout(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    RecorderState &state = Recorder();
    if (state.timer != id)
        return;
    state.timer = 0;
    state.EndSaving();
    state.RenderAll();
    for (ShortcutEditor *editor : state.editors)
    {
        // finish() in the page runs on the editor that saved; only it shows a status.
        (void)editor;
    }
    if (state.active)
        state.active->Finish(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_e9ddd7c3));
}

std::wstring Problem(const ShortcutAction &action)
{
    return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_d47f6aba)) + action.problem +
           std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_b5c8b6c8));
}

bool ParseMetadata(const Json &value, ShortcutMetadata &out)
{
    if (!value.is_object())
        return false;
    auto str = [](const Json &object, const char *key) {
        return object.contains(key) && object[key].is_string() ? object[key].get<std::string>() : std::string();
    };
    out = {};
    out.raw = value.dump();
    if (value.contains("actions") && value["actions"].is_array())
    {
        for (const Json &item : value["actions"])
        {
            out.actions.push_back({str(item, "key"), Widen(str(item, "label")), str(item, "editor"),
                                   str(item, "defaultBinding"), str(item, "binding"), Widen(str(item, "problem"))});
        }
    }
    for (const char *list : {"reserved", "warnings"})
    {
        if (!value.contains(list) || !value[list].is_array())
            continue;
        for (const Json &item : value[list])
            (std::string(list) == "reserved" ? out.reserved : out.warnings)
                .push_back({str(item, "binding"), Widen(str(item, "label"))});
    }
    if (value.contains("keys") && value["keys"].is_array())
    {
        for (const Json &item : value["keys"])
        {
            out.keys.push_back({str(item, "code"),
                                item.contains("vk") && item["vk"].is_number() ? item["vk"].get<int>() : 0,
                                Widen(str(item, "label"))});
        }
    }
    return true;
}
} // namespace

VisualPtr BuildShortcutPage(PageContext &context)
{
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_shortcut));
    SettingsModel *model = &context.model;

    // .shortcut-intro: 13px / 1.6, muted, margin -4px 8px 18px
    auto intro = std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_5132e772),
                                         Font(13.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.6f, true), TextRole::Muted);
    page.AddRaw(intro, 18.0f);
    intro->SetMargin({8.0f, -4.0f, 8.0f, 18.0f});

    // 简繁切换
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::shortcut_reserved_charset),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_d9011d4d)));
        column->Add(
            Options({BindCheck(context, L"Ctrl + Shift + F", "keybindings.toggle_character_set_ctrl_shift_f")}));
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);
    }

    // 中英文切换
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_234582b1),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_e563fad5)));
        column->Add(Options({BindCheck(context, L"Shift", "keybindings.switch_language_shift"),
                             BindCheck(context, L"Ctrl", "keybindings.switch_language_ctrl"),
                             BindCheck(context, L"Ctrl + Alt + Space", "keybindings.switch_language_ctrl_alt_space")}));
        auto cycle = Heading(L"", msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_4b49d95b));
        cycle->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(cycle);
        column->Add(Options({BindCheck(context, msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_337beb07),
                                       "keybindings.trilingual_cycle")}));
        auto guide = std::make_shared<TopRule>(std::make_shared<SystemGuide>());
        guide->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(guide);
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);
    }

    // 输入状态切换
    {
        RecorderState &state = Recorder();
        state = RecorderState{};
        state.model = model;
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_3a2e6026),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_17798ccf)));
        auto list = std::make_shared<Column>(0.0f);
        const std::pair<const char *, const wchar_t *> rows[] = {
            {"englishCandidatesHotkey", msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_837ccf6e)},
            {"fullWidthHotkey", msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_86fa1cfd)},
            {"punctuationHotkey", msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_becd8b12)}};
        const wchar_t *defaults[] = {L"Ctrl + Shift + E", L"Ctrl + Shift + Space", L"Ctrl + ."};
        for (size_t i = 0; i < std::size(rows); ++i)
        {
            auto editor = std::make_shared<ShortcutEditor>(rows[i].first, defaults[i]);
            state.editors.push_back(editor.get());
            list->Add(RuledRow(RowLabel(rows[i].second), editor, false, i > 0));
        }
        column->Add(std::make_shared<TopRule>(list));
        column->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_2967b23d)));
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);

        // applyInputStateShortcuts()
        context.OnConfig([model]() {
            RecorderState &state = Recorder();
            const Json *value = model->Find("keybindings.input_state_shortcuts");
            ShortcutMetadata metadata;
            if (!value || !ParseMetadata(*value, metadata))
                return;
            const bool changed = !state.hasMetadata || state.metadata.raw != metadata.raw;
            state.metadata = std::move(metadata);
            state.hasMetadata = true;
            state.EndSaving();
            if (changed && state.active)
                state.active->Finish();
            for (ShortcutEditor *editor : state.editors)
            {
                const ShortcutAction *action = nullptr;
                for (const auto &item : state.metadata.actions)
                {
                    if (item.editor == editor->EditorId())
                        action = &item;
                }
                if (!action)
                    continue;
                if (!action->problem.empty())
                    editor->Finish(Problem(*action));
                else if (changed || !state.active)
                    editor->Finish();
                else
                    editor->Render();
            }
        });
    }

    // 提交
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_09cbc97a),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_2364a175)));
        column->Add(Options({BindCheck(context, msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_30e5a56f),
                                       "keybindings.commit_pinyin_shift_enter")}));
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);
    }

    // 翻页方式
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_f5a46ef2),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_b16d2d44)));
        column->Add(Options({BindCheck(context, L"- / =", "general.paging_minus_equal"),
                             BindCheck(context, L", / .", "general.paging_comma_period"),
                             BindCheck(context, L"[ / ]", "general.paging_brackets"),
                             BindCheck(context, L"Shift+Tab / Tab", "general.paging_tab"),
                             BindCheck(context, L"PageUp / PageDown", "general.paging_page_up_down"),
                             BindCheck(context, msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_9d1c3bfe),
                                       "general.candidate_arrow_navigation"),
                             BindCheck(context, msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_c1610a2c),
                                       "general.candidate_horizontal_arrow_navigation"),
                             BindCheck(context, msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_d7dc2a60),
                                       "general.paging_mouse_wheel")}));
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);
    }

    // 候选操作
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_206821bd),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_e186937c)));
        auto list = std::make_shared<Column>(0.0f);
        struct Entry
        {
            const wchar_t *label;
            VisualPtr keys;
        };
        const std::vector<Entry> entries = {
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_0b368abc),
             Keys(
                 {L"Space", msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_da662420), L"1", L"|–", L"9"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_1fba9308), Keys({L"-", L"|/", L"="})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_1fba9308), Keys({L",", L"|/", L"."})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_1fba9308),
             Keys({L"Shift", L"|+", L"Tab", L"|/", L"Tab"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_1fba9308),
             Keys({L"Page Up", L"|/", L"Page Down"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_540be674), Keys({L"↑", L"|/", L"↓"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_ef82cb57),
             Keys({L"←", L"|/", L"→", L"~、", L"Backspace"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_ff25476a),
             Keys({L"Ctrl", L"|+", L"Backspace", L"~、", L"Ctrl", L"|+", L"←", L"|/", L"→"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_184fc01c), Keys({L"Delete"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_d35fdfca), Keys({L"'"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_7ec25f7c), Keys({L"[", L"|/", L"]"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_b4b99133), Keys({L"Ctrl", L"|+", L"Enter"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_8d71d173),
             Keys({L"Ctrl", L"|+", L"1", L"|–", L"9"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_a095821d), Keys({L"Enter", L"|/", L"Esc"})},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_561dc18d), Keys({L"Shift", L"|+", L"Enter"})},
        };
        for (size_t i = 0; i < entries.size(); ++i)
            list->Add(RuledRow(RowLabel(entries[i].label), entries[i].keys, true, i > 0));
        column->Add(std::make_shared<TopRule>(list));
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);
    }

    // 全局快捷键
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_a2c39c2d),
                            msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_aeeb2d01),
                            std::make_shared<Badge>(msime::i18n::trw(msime::i18n::StringId::settings_nav_advanced))));
        auto list = std::make_shared<Column>(0.0f);
        struct Entry
        {
            const wchar_t *label;
            VisualPtr keys;
            bool danger;
        };
        const std::vector<Entry> entries = {
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_c7780601),
             Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Win", L"|+", L"K"}), false},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_6feb1b76),
             Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"1–8"}), false},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_1ece6394),
             Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"C"}), false},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_d15994dc),
             Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"R"}), false},
            {msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_1a93fbf2),
             Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"T"}), true},
        };
        for (size_t i = 0; i < entries.size(); ++i)
            list->Add(RuledRow(RowLabel(entries[i].label, entries[i].danger ? TextRole::Danger : TextRole::Primary),
                               entries[i].keys, true, i > 0));
        column->Add(std::make_shared<TopRule>(list));
        page.AddRaw(std::make_shared<FlatSection>(column), 18.0f);
    }

    VisualPtr content = page.Build();
    // .shortcut-settings { padding-bottom: 24px }
    content->SetPadding({12.0f, 14.0f, 12.0f, 24.0f});
    return content;
}
} // namespace native_settings

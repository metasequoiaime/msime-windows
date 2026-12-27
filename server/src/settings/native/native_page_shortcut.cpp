#include "settings/native/native_settings_pages.h"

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

// The top border of a block (s0 `borderTop`, f0): 1px of border-neutral-faded that takes
// its own pixel.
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
            FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().borderNeutralFaded);
        msimeui::Container::Render(dr);
    }

  private:
    bool rule_ = true;
};

// c0: label on the left, keys or an editor on the right (shrink false), gap 24, padding
// 10px 20px, min-height 56px, both vertically centered.
class ShortcutRow : public msimeui::Panel
{
  public:
    ShortcutRow(VisualPtr left, VisualPtr right) : left_(left), right_(right)
    {
        AddChild(left_);
        AddChild(right_);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float inner = std::max(availableSize.width - kPaddingX * 2.0f, 0.0f);
        rightSize_ = right_->MeasureInLayout({inner, availableSize.height});
        const float leftWidth = std::max(inner - rightSize_.width - kGap, 0.0f);
        leftSize_ = left_->MeasureInLayout({leftWidth, availableSize.height});
        leftSize_.width = leftWidth;
        return {availableSize.width, std::max(56.0f, std::max(leftSize_.height, rightSize_.height) + 20.0f)};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float centerY = finalRect.y + finalRect.height * 0.5f;
        left_->ArrangeInLayout(
            {finalRect.x + kPaddingX, centerY - leftSize_.height * 0.5f, leftSize_.width, leftSize_.height});
        right_->ArrangeInLayout({finalRect.x + finalRect.width - kPaddingX - rightSize_.width,
                                 centerY - rightSize_.height * 0.5f, rightSize_.width, rightSize_.height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        left_->Render(dr);
        right_->Render(dr);
    }

  private:
    static constexpr float kGap = 24.0f;
    static constexpr float kPaddingX = 20.0f;
    VisualPtr left_;
    VisualPtr right_;
    SizeF leftSize_ = {};
    SizeF rightSize_ = {};
};

// s0: a rule across the card, then the rows with a 1px divider between them.
VisualPtr RowList(const std::vector<VisualPtr> &rows)
{
    auto list = std::make_shared<Column>(0.0f);
    for (size_t i = 0; i < rows.size(); ++i)
        list->Add(std::make_shared<TopRule>(rows[i], i > 0));
    return std::make_shared<TopRule>(list);
}

// <kbd>: 12px / 15px Segoe UI Variable, padding 4px 8px, min-width 28px, a neutral-faded
// border with a neutral bottom edge, 5px radius, `box-shadow: 0 1px 0` neutral-faded.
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
        FillRounded(dr, {box.x, box.y + 1.0f, box.width, box.height}, 5.0f, p.borderNeutralFaded);
        FillRounded(dr, box, 5.0f, Over(p.borderNeutral, p.bgElevationBase));
        FillRounded(dr, {box.x, box.y, box.width, box.height - border}, 5.0f,
                    Over(p.borderNeutralFaded, p.bgElevationBase));
        FillRounded(dr, {box.x + border, box.y + border, box.width - border * 2.0f, box.height - border * 2.0f},
                    5.0f - border, Over(p.bgNeutralFaded, p.bgElevationBase));
        DrawTextInRect(dr, text_, Style(), box, p.fgNeutral, true);
    }

  private:
    static TextStyle Style()
    {
        static const std::wstring family = IsFontInstalled(L"Segoe UI Variable")        ? L"Segoe UI Variable"
                                           : IsFontInstalled(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text"
                                                                                        : L"Segoe UI";
        TextStyle style = Font(12.0f, kWeightRegular, 15.0f / 12.0f);
        style.family = family;
        return style;
    }

    std::wstring text_;
};

// u0: caps and separators, gap 5px, right-aligned, wrapping. Tokens starting with '|' are
// separators, with '~' words (3px side margins); both 11px neutral-faded.
VisualPtr Keys(std::initializer_list<const wchar_t *> tokens)
{
    auto row = std::make_shared<Row>(5.0f);
    row->SetWrap(true, 5.0f);
    row->SetJustify(Row::Justify::End);
    row->SetAlign(Row::Align::Center);
    for (const wchar_t *token : tokens)
    {
        if (token[0] == L'|' || token[0] == L'~')
        {
            auto label =
                std::make_shared<Label>(token + 1, Font(11.0f, kWeightRegular, 18.0f / 11.0f), TextRole::Muted);
            if (token[0] == L'~')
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

// A shortcut's name (body-2); indexed for search like MakeTitle.
std::shared_ptr<Label> RowLabel(std::wstring text, TextRole role = TextRole::Primary)
{
    TextStyle style = BodyStyle();
    style.wrap = true;
    auto label = std::make_shared<Label>(text, style, role);
    IndexSettingTitle(label, std::move(text));
    return label;
}

// a0: title and caption, an optional badge, padding 20px 20px 16px.
VisualPtr Heading(std::wstring title, std::wstring description, VisualPtr badge = nullptr)
{
    auto row = std::make_shared<Row>(16.0f);
    row->SetPadding({20.0f, 20.0f, 20.0f, 16.0f});
    row->SetAlign(Row::Align::Start);
    row->Add(MakeTitleBlock(std::move(title), std::move(description)), 1.0f);
    if (badge)
        row->Add(badge);
    return row;
}

// Badge color="primary" variant="faded" rounded size="small": 21px, 6px padding.
class Badge : public msimeui::Visual
{
  public:
    explicit Badge(std::wstring text) : text_(std::move(text))
    {
    }

    SizeF Measure(const SizeF &) override
    {
        return {MeasureTextWidth(text_, Style()) + 12.0f, 21.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, bounds_.height * 0.5f, p.bgPrimaryFaded);
        StrokeRounded(dr, bounds_, bounds_.height * 0.5f, p.borderPrimaryFaded, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, p.fgPrimary, true);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style = CaptionStyle();
        style.wrap = false;
        style.weight = kWeightMedium;
        return style;
    }

    std::wstring text_;
};

// o0: the divided option list, padding 0 24px 4px.
VisualPtr Options(const std::vector<VisualPtr> &checks)
{
    auto column = std::make_shared<Column>(0.0f);
    column->SetPadding({24.0f, 0.0f, 24.0f, 4.0f});
    for (size_t i = 0; i < checks.size(); ++i)
    {
        if (i > 0)
            column->Add(std::make_shared<Divider>(Divider::Kind::Option));
        column->Add(checks[i]);
    }
    return column;
}

// f0's box: the system-hotkey steps on a neutral-faded panel, 6px radius, padding 16px 18px.
class SystemGuide : public msimeui::Container
{
  public:
    SystemGuide()
    {
        auto column = std::make_shared<Column>(4.0f);
        TextStyle titleStyle = BodyStyle();
        titleStyle.weight = kWeightBold;
        auto title = std::make_shared<Label>(L"修改或关闭 Ctrl+Space（系统）", titleStyle);
        IndexSettingTitle(title, L"修改或关闭 Ctrl+Space（系统）");
        column->Add(title);
        column->Add(MakeFadedCaption(L"请前往 Windows 系统设置修改“输入法 / 非输入法切换”的按键顺序："));
        const wchar_t *steps[] = {L"打开“设置”，进入“时间和语言” → “输入”。", L"选择“高级键盘设置” → “输入语言热键”。",
                                  L"选中“中文（简体）输入法 - 输入法 / 非输入法切换”，点击“更改按键顺序”。",
                                  L"关闭该按键顺序，或将 Ctrl+Space 改为其他不常用组合。"};
        // ol { margin: 6px 0; padding-left: 22px }, li { margin-top: 3px }
        auto list = std::make_shared<Column>(0.0f);
        list->SetMargin({0.0f, 6.0f, 0.0f, 6.0f});
        for (size_t i = 0; i < std::size(steps); ++i)
        {
            auto item = std::make_shared<ListItem>(static_cast<int>(i + 1), steps[i]);
            item->SetMargin({0.0f, 3.0f, 0.0f, 0.0f});
            list->Add(item);
        }
        column->Add(list);
        column->Add(
            MakeFadedCaption(L"不同 Windows 版本的选项名称可能略有差异；修改后如未立即生效，请重新登录或重启电脑。"));
        SetChild(column);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {18.0f, 16.0f, 18.0f, 16.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 6.0f, Over(p.bgNeutralFaded, p.bgElevationBase));
        StrokeRounded(dr, bounds_, 6.0f, p.borderNeutralFaded, 1.0f);
        msimeui::Container::Render(dr);
    }

  private:
    // <li> with its "N." marker hanging in the list's 22px left padding.
    class ListItem : public msimeui::Visual
    {
      public:
        ListItem(int number, std::wstring text) : marker_(std::to_wstring(number) + L".")
        {
            text_.Set(std::move(text), CaptionStyle());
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
            const D2D1_COLOR_F color = CurrentPalette().fgNeutralFaded;
            const float textX = bounds_.x + 22.0f;
            // The marker ends a space before the text.
            TextStyle marker = CaptionStyle();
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

// A card with no padding of its own (<Card padding={0}>).
VisualPtr FlatCard(VisualPtr content)
{
    return std::make_shared<Section>(std::move(content), 0.0f);
}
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
            return L"未绑定";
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

// Button size="small" variant="outline": 26px tall, 8px padding, 12px medium label;
// `highlighted` (recording) fills it neutral-faded.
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
        return {MeasureTextWidth(text_, Style()) + 16.0f, 26.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const bool hot = (highlighted_ || hovered_) && !disabled_;
        FillRounded(dr, bounds_, 4.0f, hot ? Over(p.bgNeutralFaded, p.bgElevationBase) : p.bgElevationBase);
        StrokeRounded(dr, bounds_, 4.0f, disabled_ ? p.borderDisabled : p.borderNeutral, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, disabled_ ? p.fgDisabled : p.fgNeutral, true);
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

    void SetHighlighted(bool highlighted)
    {
        highlighted_ = highlighted;
        InvalidateVisual();
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        InvalidateVisual();
    }

    static TextStyle Style()
    {
        TextStyle style = ControlStyle();
        style.weight = kWeightMedium;
        return style;
    }

  protected:
    bool highlighted_ = false;
    bool hovered_ = false;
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
        clear_ = std::make_shared<ActionButton>(L"清空");
        reset_ = std::make_shared<ActionButton>(L"恢复默认");
        confirm_ = std::make_shared<ActionButton>(L"仍然绑定");
        cancel_ = std::make_shared<ActionButton>(L"取消");
        for (ActionButton *button : {static_cast<ActionButton *>(record_.get()), clear_.get(), reset_.get()})
            button->SetDisabled(true);

        auto actions = std::make_shared<Row>(6.0f);
        actions->SetWrap(true, 6.0f);
        actions->SetAlign(Row::Align::Start);
        actions->Add(record_);
        actions->Add(clear_);
        actions->Add(reset_);
        status_ = std::make_shared<Label>(L"", CaptionStyle(), TextRole::Muted);
        statusBox_ = std::make_shared<Hideable>(status_, false);
        auto confirmation = std::make_shared<Row>(6.0f);
        confirmation->SetWrap(true, 6.0f);
        confirmation->SetAlign(Row::Align::Start);
        confirmation->Add(confirm_);
        confirmation->Add(cancel_);
        confirmationBox_ = std::make_shared<Hideable>(confirmation, false);
        // d0: <View gap={1.5} align="end">.
        auto column = std::make_shared<Column>(6.0f);
        column->SetHorizontalContentAlignment(msimeui::HorizontalAlignment::Trailing);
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
            width = std::max(width, MeasureTextWidth(status_->GetText(), CaptionStyle()));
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
        record_->SetHighlighted(false);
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
        record_->SetHighlighted(true);
        record_->SetText(L"请按下快捷键");
        SetStatus(L"Ctrl + 字母、数字、F1–F12、标点、Space，可加 Shift；Esc 取消，Tab 离开。");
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
            SetStatus(L"请选择 Ctrl + 字母、数字、F1–F12、标点、Space，可加 Shift。");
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
            SetStatus(state.Format(binding) + L" 用于" + owner + L"。");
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
            Finish(state.Format(binding) + L" 与常用的“" + warning +
                   L"”快捷键冲突，绑定后会覆盖当前软件的这项操作。仍要绑定吗？");
            pending_ = binding;
            state.active = this;
            confirmationBox_->SetVisible(true);
            return;
        }
        const std::string key = action->key;
        Finish(L"正在保存…");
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
        state.active->Finish(L"保存未完成，请重试。");
}

std::wstring Problem(const ShortcutAction &action)
{
    return L"此快捷键已停用：" + action.problem + L"。请重新绑定。";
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

std::wstring LanguageSwitchFollowLabel(const SettingsModel &model)
{
    return model.GetString("input.mode", "chinese") == "japanese" ? L"跟随默认语言（日文 ↔ 英语）"
                                                                  : L"跟随默认语言（中文 ↔ 英语）";
}
} // namespace

VisualPtr BuildShortcutPage(PageContext &context)
{
    PageBuilder page(L"快捷键");
    SettingsModel *model = &context.model;

    // <View paddingInline={2}><Text variant="body-2" color="neutral-faded">
    TextStyle introStyle = BodyStyle();
    introStyle.wrap = true;
    auto intro = std::make_shared<Label>(L"各快捷键的生效范围见下方说明。", introStyle, TextRole::Muted);
    auto introBox = std::make_shared<msimeui::Container>(intro);
    introBox->SetPadding({8.0f, 0.0f, 8.0f, 0.0f});
    page.AddRaw(introBox, kPageGap);

    // 简繁切换
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(L"简繁切换", L"仅在中文输入状态生效，切换时保留正在输入的内容"));
        column->Add(
            Options({BindCheck(context, L"Ctrl + Shift + F", "keybindings.toggle_character_set_ctrl_shift_f")}));
        page.AddRaw(FlatCard(column), kPageGap);
    }

    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(L"中日文切换", L""));
        column->Add(Options({BindCheck(context, L"Ctrl + Shift + R", "keybindings.toggle_japanese_ctrl_shift_r")}));
        page.AddRaw(FlatCard(column), kPageGap);
    }

    // 切换输入语言
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(
            Heading(L"切换输入语言", L"以下快捷键共用同一个切换目标；Ctrl+Space 由 Windows 系统管理，此处不控制"));
        column->Add(Options({BindCheck(context, L"Shift", "keybindings.switch_language_shift"),
                             BindCheck(context, L"Ctrl", "keybindings.switch_language_ctrl"),
                             BindCheck(context, L"Ctrl + Alt + Space", "keybindings.switch_language_ctrl_alt_space")}));
        const std::wstring followLabel = LanguageSwitchFollowLabel(*model);
        auto target = BindDropdown(context, "keybindings.language_switch_target",
                                   Options({{"follow", followLabel.c_str()}, {"chinese_japanese", L"中文 ↔ 日文"}}));
        context.OnConfig([weak = std::weak_ptr<Dropdown>(target), model]() {
            auto control = weak.lock();
            if (!control)
                return;
            const std::wstring label = LanguageSwitchFollowLabel(*model);
            auto options = control->GetOptions();
            if (options.empty() || options.front().label == label)
                return;
            options.front().label = label;
            control->SetOptions(std::move(options));
        });
        column->Add(RowList({std::make_shared<ShortcutRow>(RowLabel(L"切换目标"), target)}));
        auto guide = std::make_shared<TopRule>(std::make_shared<SystemGuide>());
        guide->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(guide);
        page.AddRaw(FlatCard(column), kPageGap);
    }

    // 输入状态切换
    {
        RecorderState &state = Recorder();
        state = RecorderState{};
        state.model = model;
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(L"输入状态切换",
                            L"支持 Ctrl 或 Ctrl+Shift 组合。英文候选模式仅在中文输入状态生效，再按一次回到拼音输入"));
        std::vector<VisualPtr> editorRows;
        const std::pair<const char *, const wchar_t *> rows[] = {{"englishCandidatesHotkey", L"切换英文候选模式"},
                                                                 {"fullWidthHotkey", L"全角 / 半角切换"},
                                                                 {"punctuationHotkey", L"中文 / 英文标点切换"}};
        const wchar_t *defaults[] = {L"Ctrl + Shift + E", L"Ctrl + Shift + Space", L"Ctrl + ."};
        for (size_t i = 0; i < std::size(rows); ++i)
        {
            auto editor = std::make_shared<ShortcutEditor>(rows[i].first, defaults[i]);
            state.editors.push_back(editor.get());
            editorRows.push_back(std::make_shared<ShortcutRow>(RowLabel(rows[i].second), editor));
        }
        column->Add(RowList(editorRows));
        // <View paddingInline={5} paddingBottom={4}>, right under the last row.
        auto note = MakeFadedCaption(L"全半角和标点快捷键在中英文状态下均生效。绑定后会占用当前软件的同名快捷键；"
                                     L"标点模式锁定时，仍接收标点快捷键，标点模式保持锁定。");
        auto noteBox = std::make_shared<msimeui::Container>(note);
        noteBox->SetPadding({20.0f, 0.0f, 20.0f, 16.0f});
        column->Add(noteBox);
        page.AddRaw(FlatCard(column), kPageGap);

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
        column->Add(Heading(L"提交", L"双拼方案下，Enter 提交原始输入，Shift + Enter 提交转换后的全拼。"
                                     L"敲大写字母时 Shift 常常没松开就按了回车，容易误触，可在此关闭"));
        column->Add(
            Options({BindCheck(context, L"Shift + Enter 提交转换后的全拼", "keybindings.commit_pinyin_shift_enter")}));
        page.AddRaw(FlatCard(column), kPageGap);
    }

    // 翻页方式
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(L"翻页方式", L"勾选启用对应的候选翻页键。左 / 右只在候选窗为横排时生效：光标在拼音末尾时"
                                         L"右键移动高亮，左键回到第一个候选后再按才移动光标。滚轮翻页依赖系统设置"
                                         L"「当我悬停在非活动窗口上方时滚动它们」，该项关闭时滚轮不会到达候选窗口"));
        column->Add(Options(
            {BindCheck(context, L"- / =", "general.paging_minus_equal"),
             BindCheck(context, L", / .", "general.paging_comma_period"),
             BindCheck(context, L"[ / ]", "general.paging_brackets"),
             BindCheck(context, L"Shift+Tab / Tab", "general.paging_tab"),
             BindCheck(context, L"PageUp / PageDown", "general.paging_page_up_down"),
             BindCheck(context, L"上 / 下（移动候选项）", "general.candidate_arrow_navigation"),
             BindCheck(context, L"左 / 右（横排时移动候选项）", "general.candidate_horizontal_arrow_navigation"),
             BindCheck(context, L"鼠标滚轮", "general.paging_mouse_wheel")}));
        page.AddRaw(FlatCard(column), kPageGap);
    }

    // 候选操作
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(L"候选操作", L"输入和选取候选词时使用"));
        struct Entry
        {
            const wchar_t *label;
            VisualPtr keys;
        };
        const std::vector<Entry> entries = {
            {L"选择候选（未开启“小键盘输入数字”时，小键盘同样可用）", Keys({L"Space", L"~或", L"1", L"|–", L"9"})},
            {L"选择第二 / 第三候选（需在“输入”中勾选，左右 Shift、左右 Ctrl 也可一并勾选）", Keys({L";", L"|/", L"'"})},
            {L"向前 / 向后翻页", Keys({L"-", L"|/", L"="})},
            {L"向前 / 向后翻页", Keys({L",", L"|/", L"."})},
            {L"向前 / 向后翻页", Keys({L"Shift", L"|+", L"Tab", L"|/", L"Tab"})},
            {L"向前 / 向后翻页", Keys({L"Page Up", L"|/", L"Page Down"})},
            {L"移动候选项", Keys({L"↑", L"|/", L"↓"})},
            {L"编辑输入串", Keys({L"←", L"|/", L"→", L"~、", L"Backspace"})},
            {L"按音节删除 / 按音节移动光标",
             Keys({L"Ctrl", L"|+", L"Backspace", L"~、", L"Ctrl", L"|+", L"←", L"|/", L"→"})},
            {L"删除光标后的字母", Keys({L"Delete"})},
            {L"手动分隔拼音（如 xi'an）", Keys({L"'"})},
            {L"以词定字：上屏高亮候选的首字 / 末字（可在“输入”中改为 - / =）", Keys({L"[", L"|/", L"]"})},
            {L"上屏高亮候选的译文（需开启候选中英互译；有多条释义时再选一条）", Keys({L"Ctrl", L"|+", L"Enter"})},
            {L"上屏指定序号候选的译文（需开启候选中英互译）", Keys({L"Ctrl", L"|+", L"1", L"|–", L"9"})},
            {L"提交原始输入 / 取消输入", Keys({L"Enter", L"|/", L"Esc"})},
            {L"提交拼音（双拼方案下提交转换后的全拼，可在上方关闭）", Keys({L"Shift", L"|+", L"Enter"})},
        };
        std::vector<VisualPtr> rows;
        for (const auto &entry : entries)
            rows.push_back(std::make_shared<ShortcutRow>(RowLabel(entry.label), entry.keys));
        column->Add(RowList(rows));
        page.AddRaw(FlatCard(column), kPageGap);
    }

    // 全局快捷键
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(Heading(L"全局快捷键", L"程序运行时全局生效；重启、退出和清缓存主要用于维护与调试",
                            std::make_shared<Badge>(L"高级")));
        struct Entry
        {
            const wchar_t *label;
            VisualPtr keys;
            bool danger;
        };
        const std::vector<Entry> entries = {
            {L"打开屏幕键盘", Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Win", L"|+", L"K"}), false},
            {L"删除当前候选窗口中的第 1–8 项", Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"1–8"}), false},
            {L"清除输入法引擎缓存", Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"C"}), false},
            {L"重启输入法服务", Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"R"}), false},
            {L"立即退出输入法服务", Keys({L"Ctrl", L"|+", L"Shift", L"|+", L"Alt", L"|+", L"T"}), true},
        };
        std::vector<VisualPtr> rows;
        for (const auto &entry : entries)
            rows.push_back(std::make_shared<ShortcutRow>(
                RowLabel(entry.label, entry.danger ? TextRole::Danger : TextRole::Primary), entry.keys));
        column->Add(RowList(rows));
        page.AddRaw(FlatCard(column), kPageGap);
    }

    return page.Build();
}
} // namespace native_settings

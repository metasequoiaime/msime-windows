#include "settings/native/native_page_skin_common.h"
#include "msime_i18n/i18n.h"

#include "msimeui/DeviceResources.h"

#include <algorithm>
#include <cmath>

// partials/floating-toolbar.html + modules/floating-toolbar.ts + floating-toolbar.css.
namespace native_settings
{
namespace
{
using skinpreview::Band;
using skinpreview::FlushCard;

const char *const kToolbarItems[6] = {"fullwidth", "punctuation",     "character_set",
                                      "emoji",     "screen_keyboard", "settings"};

D2D1_COLOR_F DividerColor()
{
    return CurrentPalette().divider;
}

D2D1_COLOR_F BorderColor()
{
    return CurrentPalette().border;
}

// `.floating-toolbar-setting-row`: `padding: 20px 24px`.
std::shared_ptr<Band> SettingBand(VisualPtr content)
{
    return std::make_shared<Band>(std::move(content), Thickness{24.0f, 20.0f, 24.0f, 20.0f});
}

std::shared_ptr<Label> PreviewLabel(float marginBottom)
{
    TextStyle style;
    style.size = kFontCaption;
    auto label =
        std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::common_preview), style, TextRole::Muted);
    label->SetMargin({0.0f, 0.0f, 0.0f, marginBottom});
    return label;
}

D2D1_COLOR_F ParseTextOverride(const std::string &value)
{
    D2D1_COLOR_F color = {};
    if (value.empty() || value == "auto" || !ParseCssColor(value, color))
        return {};
    return color;
}

// `.floating-toolbar-required-option`: a checked, disabled box (`opacity: 0.72` on the
// input only, the label keeps its color) with "始终显示" pushed to the right.
class RequiredOption : public msimeui::Visual
{
  public:
    RequiredOption()
    {
        text_.Set(msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_234582b1), BodyStyle());
        TextStyle note;
        note.size = kFontCaption;
        note_.Set(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_ba522e99), note);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        // padding 8px 4px around the 18px box (Chrome margins 3px 3px 3px 4px), min-height 34px.
        const SizeF label = text_.Measure(availableSize.width);
        return {availableSize.width, std::max(34.0f, std::max(24.0f, label.height) + 16.0f)};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const RectF box = {bounds_.x + 4.0f + 4.0f, bounds_.y + (bounds_.height - 24.0f) * 0.5f + 3.0f, 18.0f, 18.0f};
        PushOpacity(dr, 0.72f);
        FillRounded(dr, box, 2.0f, p.checkboxChecked);
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        if (ID2D1SolidColorBrush *white = dr.GetSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)))
        {
            D2D1_MATRIX_3X2_F previous;
            target->GetTransform(&previous);
            target->SetTransform(D2D1::Matrix3x2F::Rotation(45.0f) *
                                 D2D1::Matrix3x2F::Translation(box.x + 9.0f, box.y + 8.5f) * previous);
            target->FillRectangle(D2D1::RectF(1.0f, -5.5f, 3.0f, 5.5f), white);
            target->FillRectangle(D2D1::RectF(-3.0f, 3.5f, 3.0f, 5.5f), white);
            target->SetTransform(previous);
        }
        PopOpacity(dr);
        const float textX = box.x + 18.0f + 3.0f + 8.0f;
        const SizeF label = text_.Measure(bounds_.width);
        text_.Draw(dr, {textX, bounds_.y + (bounds_.height - label.height) * 0.5f}, p.text, bounds_.width);
        const SizeF note = note_.Measure(bounds_.width);
        note_.Draw(dr,
                   {bounds_.x + bounds_.width - 4.0f - note.width, bounds_.y + (bounds_.height - note.height) * 0.5f},
                   p.textMuted, bounds_.width);
    }

  private:
    TextLayout text_;
    TextLayout note_;
};

// `.caret-state-option-title` row: 14px title with the hairline stroke, and the shared
// description rule (12px, line-height 1.6, margin-top 4px).
VisualPtr OptionTitle(std::wstring title, std::wstring description)
{
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeSubTitle(std::move(title)));
    column->Add(MakeDescription(std::move(description)));
    return column;
}

// `.floating-toolbar-appearance .section-header { padding: 16px 24px; gap: 16px }`.
VisualPtr AppearanceRow(std::wstring title, std::wstring description, VisualPtr control)
{
    auto row = MakeRow(std::move(title), std::move(description), std::move(control));
    return std::make_shared<Band>(row, Thickness{24.0f, 16.0f, 24.0f, 16.0f});
}
} // namespace

VisualPtr BuildFloatingToolbarPage(PageContext &context)
{
    SettingsModel *model = &context.model;
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_floating_toolbar));

    // ---- Toolbar card -------------------------------------------------------------
    auto toolbarCard = std::make_shared<FlushCard>();
    toolbarCard->Add(SettingBand(std::make_shared<SettingRow>(
        MakeTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_eaa1d9d5),
                       msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_23986777)),
        BindToggle(context, "general.floating_toolbar"))));

    auto autoHide = SettingBand(
        std::make_shared<SettingRow>(OptionTitle(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_7ca880fa),
                                                 msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_7b7cb643)),
                                     BindToggle(context, "general.floating_toolbar_auto_hide")));
    autoHide->SetTopRule(DividerColor);
    toolbarCard->Add(autoHide);

    // `.ftb-auto-hide-delay-row`: indented 48px, `is-disabled` while auto hide is off.
    auto delay = std::make_shared<Band>(
        std::make_shared<SettingRow>(OptionTitle(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_c922cc67),
                                                 msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_e27e80de)),
                                     BindStepper(context, "general.floating_toolbar_auto_hide_delay", 1, 60)),
        Thickness{48.0f, 20.0f, 24.0f, 20.0f});
    toolbarCard->Add(delay);

    auto shadowRow = SettingBand(
        std::make_shared<SettingRow>(OptionTitle(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_39f0881c),
                                                 msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_b7ecc239)),
                                     BindToggle(context, "general.floating_toolbar_shadow")));
    shadowRow->SetTopRule(DividerColor);
    toolbarCard->Add(shadowRow);

    auto toolbar = std::make_shared<skinpreview::ToolbarPreview>();
    auto host = std::make_shared<Band>(toolbar, Thickness{0.0f, 14.0f, 0.0f, 22.0f});
    auto previewColumn = std::make_shared<Column>(0.0f);
    previewColumn->Add(PreviewLabel(28.0f));
    previewColumn->Add(host);
    auto preview = std::make_shared<Band>(previewColumn, Thickness{24.0f, 20.0f, 24.0f, 30.0f});
    preview->SetMinHeight(190.0f);
    preview->SetTopRule(BorderColor);
    preview->SetBackground([]() {
        const Palette &p = CurrentPalette();
        return p.light ? Rgba(0, 0, 0, 0.03f) : p.surfaceSubtle;
    });
    toolbarCard->Add(preview);
    page.AddRaw(toolbarCard);

    // ---- Caret state indicator card -------------------------------------------------
    auto caretCard = std::make_shared<FlushCard>();
    auto heading = SettingBand(std::make_shared<SettingRow>(
        MakeTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_71e17a41),
                       msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_7d21def6)),
        nullptr));
    heading->SetBottomRule(DividerColor);
    caretCard->Add(heading);
    caretCard->Add(SettingBand(
        std::make_shared<SettingRow>(OptionTitle(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_ae312062),
                                                 msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_a901b3c1)),
                                     BindToggle(context, "general.caret_state_indicator"))));
    caretCard->Add(SettingBand(
        std::make_shared<SettingRow>(OptionTitle(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_51ce0256),
                                                 msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_7081170b)),
                                     BindToggle(context, "general.caret_state_indicator_on_focus"))));

    Dropdown::Options compact;
    compact.compact = true;
    caretCard->Add(SettingBand(std::make_shared<SettingRow>(
        OptionTitle(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_3c380400),
                    msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_b858c13b)),
        BindDropdown(context, "general.caret_state_indicator_position",
                     Options({{"top-left", msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_da94df86)},
                              {"top", msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_03ecb9e0)},
                              {"top-right", msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_be72e830)},
                              {"bottom-left", msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_94896278)},
                              {"bottom", msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_8f0daaeb)},
                              {"bottom-right", msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_cb380c98)}}),
                     compact))));

    auto caret = std::make_shared<skinpreview::CaretStatePreview>();
    auto caretColumn = std::make_shared<Column>(0.0f);
    caretColumn->Add(PreviewLabel(28.0f));
    caretColumn->Add(caret);
    auto caretPreview = std::make_shared<Band>(caretColumn, Thickness{24.0f, 20.0f, 24.0f, 30.0f});
    caretPreview->SetTopRule(BorderColor);
    caretPreview->SetBackground([]() { return CurrentPalette().surfaceSubtle; });
    caretCard->Add(caretPreview);
    page.AddRaw(caretCard);

    // ---- Scale and icon size ------------------------------------------------------
    std::vector<VisualPtr> appearanceRows;
    appearanceRows.push_back(
        AppearanceRow(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_f728366f),
                      msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_7f1b51f7),
                      BindDropdown(context, "general.floating_toolbar_scale",
                                   Options({{"0.75", L"75%"}, {"1", L"100%"}, {"1.25", L"125%"}, {"1.5", L"150%"}}),
                                   compact, ValueKind::Number)));
    appearanceRows.push_back(AppearanceRow(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_4fe0b68d),
                                           msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_4f9b3bd3),
                                           BindDropdown(context, "general.floating_toolbar_font_size",
                                                        Options({{"16", L"16"},
                                                                 {"18", L"18"},
                                                                 {"20", L"20"},
                                                                 {"22", L"22"},
                                                                 {"24", L"24"},
                                                                 {"26", L"26"},
                                                                 {"28", L"28"}}),
                                                        compact, ValueKind::Integer)));
    page.AddSection(MakeRows(appearanceRows));

    // ---- Components ---------------------------------------------------------------
    auto components = std::make_shared<Column>(0.0f);
    components->Add(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_025773ce),
                            msime::i18n::trw(msime::i18n::StringId::settings_toolbar_s_49bc553b), nullptr));
    auto list = std::make_shared<Column>(0.0f);
    list->Add(std::make_shared<RequiredOption>());
    const wchar_t *labels[6] = {msime::i18n::trw(msime::i18n::StringId::tsf_langbar_fullwidth_tooltip),
                                msime::i18n::trw(msime::i18n::StringId::tsf_langbar_punctuation_desc),
                                msime::i18n::trw(msime::i18n::StringId::shortcut_reserved_charset),
                                msime::i18n::trw(msime::i18n::StringId::emoji_window_title),
                                msime::i18n::trw(msime::i18n::StringId::settings_nav_screenkb),
                                msime::i18n::trw(msime::i18n::StringId::settings_window_title)};
    for (int i = 0; i < 6; ++i)
    {
        list->Add(std::make_shared<Divider>(Divider::Kind::Option));
        list->Add(BindCheck(context, labels[i], std::string("general.floating_toolbar_") + kToolbarItems[i]));
    }
    components->Add(std::make_shared<Band>(list, Thickness{20.0f, 0.0f, 20.0f, 10.0f}));
    page.AddSection(components);

    std::weak_ptr<Band> weakDelay = delay;
    auto sync = [model, toolbar, caret, weakDelay]() {
        if (auto row = weakDelay.lock())
            row->SetDimmed(!model->GetBool("general.floating_toolbar_auto_hide", false));

        const std::string skin = model->GetString("appearance.candidate_skin", "fluent");
        skinpreview::ToolbarPreview::Options options;
        const double scale = model->GetNumber("general.floating_toolbar_scale", 1.0);
        options.scale = std::isfinite(scale) && scale > 0.0 ? static_cast<float>(scale) : 1.0f;
        const double iconSize = model->GetNumber("general.floating_toolbar_font_size", 22.0);
        options.iconSize = iconSize > 0.0 ? static_cast<float>(iconSize) : 22.0f;
        options.shadow = model->GetBool("general.floating_toolbar_shadow", true);
        options.centered = true;
        for (int i = 0; i < 6; ++i)
            options.items[i] =
                model->GetBool(std::string("general.floating_toolbar_") + kToolbarItems[i], options.items[i]);
        toolbar->Set(skinpreview::ResolveToolbarLook(*model, skin,
                                                     skinpreview::ResolveSurfaceLight(*model, "appearance.theme_ftb")),
                     options);

        const bool candLight = skinpreview::ResolveSurfaceLight(*model, "appearance.theme_cand");
        caret->Set(skinpreview::ResolveCandidateLook(*model, skin, candLight),
                   model->GetString("general.caret_state_indicator_position", "top-left"),
                   ParseTextOverride(model->GetString("appearance.cand_text_color", "auto")));
    };
    context.OnConfig(sync);
    return page.Build();
}
} // namespace native_settings

#include "settings/native/native_page_dictionary_panel.h"
#include "msime_i18n/i18n.h"

// partials/tools-settings.html + modules/tools-settings.ts + styles/modules/tools-settings.css
namespace native_settings
{
namespace
{
// `.section-header` with `align-items: flex-start` and the toggle nudged down 2px
// (clipboard / U / E / M sections and the quick-phrase heading).
class TopAlignedRow : public msimeui::Panel
{
  public:
    TopAlignedRow(VisualPtr left, VisualPtr control, float controlTop)
        : left_(std::move(left)), control_(std::move(control)), controlTop_(controlTop)
    {
        AddChild(left_);
        AddChild(control_);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        constexpr float kGap = 10.0f;
        controlSize_ = control_->MeasureInLayout(availableSize);
        leftSize_ = left_->MeasureInLayout(
            {std::max(0.0f, availableSize.width - controlSize_.width - kGap), availableSize.height});
        return {availableSize.width, std::max(leftSize_.height, controlSize_.height + controlTop_)};
    }

    void Arrange(const RectF &finalRect) override
    {
        constexpr float kGap = 10.0f;
        bounds_ = finalRect;
        control_->ArrangeInLayout({finalRect.x + finalRect.width - controlSize_.width, finalRect.y + controlTop_,
                                   controlSize_.width, controlSize_.height});
        left_->ArrangeInLayout(
            {finalRect.x, finalRect.y, std::max(0.0f, finalRect.width - controlSize_.width - kGap), leftSize_.height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        for (const auto &child : children_)
            child->Render(dr);
    }

  private:
    VisualPtr left_;
    VisualPtr control_;
    float controlTop_ = 0.0f;
    SizeF leftSize_ = {};
    SizeF controlSize_ = {};
};

// Title + `.quick-phrase-description` (the shared description, max-width 52em).
VisualPtr QuickTitleBlock(const std::wstring &title, const std::wstring &description)
{
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeTitle(title, description));
    auto desc = MakeDescription(description);
    desc->SetMaxWidth(52.0f * kFontCaption);
    column->Add(desc);
    return column;
}

VisualPtr DetailsRow(PageContext &context, const std::wstring &title, const std::wstring &description,
                     const std::shared_ptr<ToggleSwitch> &toggle)
{
    (void)context;
    auto row = MakeRow(title, description, toggle, true);
    // .toggle-section-details .section-header { padding: 2px 0 }
    row->SetMargin({0.0f, 2.0f, 0.0f, 2.0f});
    return row;
}

std::shared_ptr<Label> MakeDisabledHint()
{
    TextStyle style;
    style.size = kFontCaption;
    auto hint = std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d751ffaf), style,
                                        TextRole::Muted);
    hint->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
    return hint;
}

// A toggle-section: expander + master switch, details that open below it. The sub
// switches keep showing their state but are greyed out while the master is off.
struct ToggleSection
{
    std::shared_ptr<Column> body;
    std::shared_ptr<Column> details;
};

ToggleSection MakeToggleSection(PageContext &context, const std::wstring &title, const std::string &masterPath,
                                std::function<void(bool disabled)> applyDisabled, std::shared_ptr<Hideable> &hintOut)
{
    ToggleSection section;
    section.body = std::make_shared<Column>(0.0f);
    auto expander = MakeExpander(title);
    auto master = BindToggle(context, masterPath);
    section.body->Add(std::make_shared<SettingRow>(expander, master));
    section.details = std::make_shared<Column>(0.0f);
    // margin: 4px 0 0 18px. On the inner column: a margin on the Hideable would still
    // take room while the details are display: none.
    section.details->SetMargin({18.0f, 4.0f, 0.0f, 0.0f});
    auto details = std::make_shared<Hideable>(section.details, false);
    section.body->Add(details);
    BindExpander(expander, details);
    hintOut = std::make_shared<Hideable>(MakeDisabledHint(), false);
    std::weak_ptr<Hideable> hint = hintOut;
    SettingsModel *model = &context.model;
    context.OnConfig([model, masterPath, applyDisabled, hint]() {
        const bool disabled = !model->GetBool(masterPath);
        if (applyDisabled)
            applyDisabled(disabled);
        if (auto locked = hint.lock())
            locked->SetVisible(disabled);
    });
    return section;
}

std::shared_ptr<Label> DetailsDescription(const std::wstring &text)
{
    auto label = MakeDescription(text);
    // .toggle-section-details .input-setting-description { margin-top: 0 }
    label->SetMargin({0.0f, 0.0f, 0.0f, 0.0f});
    return label;
}
} // namespace

VisualPtr BuildToolsPage(PageContext &context)
{
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_tools));

    // 剪贴板管理
    page.AddSection(std::make_shared<TopAlignedRow>(
        QuickTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_6f7c30e3),
                        msime::i18n::trw(msime::i18n::StringId::settings_tools_s_7db2f43d)),
        BindToggle(context, "utility.clipboard_history"), 2.0f));

    // 候选混输
    {
        auto zhEn = BindToggle(context, "general.cn_en_mixed_input");
        auto emoji = BindToggle(context, "general.emoji_mixed_input");
        auto kaomoji = BindToggle(context, "general.kaomoji_mixed_input");
        auto symbol = BindToggle(context, "general.symbol_mixed_input");
        auto quickCandidates = BindToggle(context, "utility.quick_phrase_candidates");
        auto quickFrequency = BindToggle(context, "utility.quick_phrase_frequency");
        auto dateTime = BindToggle(context, "utility.date_time_candidates");
        auto dateMenu = BindToggle(context, "utility.date_time_menu");
        Dropdown::Options frequency;
        frequency.minWidth = 110.0f;
        auto trigger = BindDropdown(context, "general.cn_en_mixed_input_min_chars", NumberOptions(1, 8), frequency,
                                    ValueKind::Integer);
        std::vector<std::shared_ptr<ToggleSwitch>> subs = {zhEn,           emoji,    kaomoji, symbol, quickCandidates,
                                                           quickFrequency, dateTime, dateMenu};
        std::shared_ptr<Hideable> hint;
        ToggleSection section = MakeToggleSection(
            context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_cf2adf1c), "utility.mixed_candidates",
            [subs, trigger](bool disabled) {
                for (const auto &toggle : subs)
                    toggle->SetDisabled(disabled);
                trigger->SetDisabled(disabled);
            },
            hint);
        auto &details = *section.details;
        details.Add(DetailsDescription(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_0731f233)));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_2d3cc90a),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_04e4090b), zhEn));
        auto triggerRow = MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_e621296f),
                                  msime::i18n::trw(msime::i18n::StringId::settings_tools_s_e5edea8a), trigger, true);
        triggerRow->SetMargin({0.0f, 2.0f, 0.0f, 2.0f});
        auto triggerBlock = std::make_shared<Dimmable>(triggerRow);
        // .frequency-option-content { margin-top: 8px }
        triggerBlock->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        std::weak_ptr<Dimmable> weakBlock = triggerBlock;
        SettingsModel *model = &context.model;
        context.OnConfig([weakBlock, model]() {
            if (auto block = weakBlock.lock())
                block->SetDisabled(!model->GetBool("general.cn_en_mixed_input"));
        });
        details.Add(triggerBlock);
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_503f6dbb),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_caee6529), emoji));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_e1453baf),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_539a60c4), kaomoji));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_34a90c8d),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_472a68fd), symbol));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_c9489572),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_7d1a026d), quickCandidates));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_3d6ae659),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_02167a36), quickFrequency));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_78ad21f3),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_65df2c88), dateTime));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_70b892d4),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_1bef20d7), dateMenu));
        details.Add(hint);
        page.AddSection(section.body);
    }

    // 语言栏
    {
        auto imeMode = BindToggle(context, "language_bar.show_ime_mode");
        auto doubleSingle = BindToggle(context, "language_bar.show_double_single_byte");
        auto punctuation = BindToggle(context, "language_bar.show_punctuation");
        std::vector<std::shared_ptr<ToggleSwitch>> subs = {imeMode, doubleSingle, punctuation};
        std::shared_ptr<Hideable> hint;
        ToggleSection section = MakeToggleSection(
            context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_8052988b), "language_bar.enabled",
            [subs](bool disabled) {
                for (const auto &toggle : subs)
                    toggle->SetDisabled(disabled);
            },
            hint);
        auto &details = *section.details;
        details.Add(DetailsDescription(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_ecb2b599)));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_6c3d7c2e),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_d690e1e5), imeMode));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_2c37c594),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_db827be1), doubleSingle));
        details.Add(DetailsRow(context, msime::i18n::trw(msime::i18n::StringId::settings_tools_s_40ad07a4),
                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_0f08cd43), punctuation));
        details.Add(hint);
        page.AddSection(section.body);
    }

    // 快捷短语(K 模式): .dict-card.quick-phrase-card
    auto panel = std::make_shared<DictionaryPanel>(context, DictionaryPanel::Kind::Quick);
    {
        auto body = std::make_shared<Column>(0.0f);
        auto heading = std::make_shared<TopAlignedRow>(
            QuickTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_bb9672fb),
                            msime::i18n::trw(msime::i18n::StringId::settings_tools_s_754cb8de)),
            BindToggle(context, "utility.quick_phrase"), 2.0f);
        // .quick-phrase-heading { padding: 20px 24px 4px }
        heading->SetMargin({24.0f, 20.0f, 24.0f, 4.0f});
        body->Add(heading);
        panel->AddTo(*body);
        page.AddRaw(std::make_shared<PageCard>(body, PageCard::Style::DictCard, Thickness{}), 18.0f);
    }
    // .quick-phrase-export-section: padding 4px 24px, row min-height 42px without a divider.
    page.AddRaw(std::make_shared<PageCard>(MakeExportRow(
                                               msime::i18n::trw(msime::i18n::StringId::settings_tools_s_afccb892),
                                               [panel]() { panel->Export("quick"); }, 42.0f, false),
                                           PageCard::Style::Section, Thickness{24.0f, 4.0f, 24.0f, 4.0f}),
                18.0f);

    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_2153fd88),
                            msime::i18n::trw(msime::i18n::StringId::settings_tools_s_ea7beb2f),
                            BindToggle(context, "utility.date_time_mode")));
    page.AddSection(std::make_shared<TopAlignedRow>(
        QuickTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_57a34093),
                        msime::i18n::trw(msime::i18n::StringId::settings_tools_s_f7ab95f7)),
        BindToggle(context, "utility.radical_mode"), 2.0f));
    page.AddSection(std::make_shared<TopAlignedRow>(
        QuickTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_da63f1e6),
                        msime::i18n::trw(msime::i18n::StringId::settings_tools_s_e51e7418)),
        BindToggle(context, "utility.emoji_mode"), 2.0f));
    page.AddSection(std::make_shared<TopAlignedRow>(
        QuickTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_b86e9bca),
                        msime::i18n::trw(msime::i18n::StringId::settings_tools_s_3ef403a7)),
        BindToggle(context, "utility.kaomoji_mode"), 2.0f));
    page.AddSection(std::make_shared<TopAlignedRow>(
        QuickTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_061a5218),
                        msime::i18n::trw(msime::i18n::StringId::settings_tools_s_675f4b79)),
        BindToggle(context, "utility.symbol_mode"), 2.0f));

    const auto centered = [&context](const std::wstring &title, const std::wstring &description,
                                     const std::string &path) {
        return std::make_shared<SettingRow>(QuickTitleBlock(title, description), BindToggle(context, path));
    };
    page.AddSection(centered(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_c24dccba),
                             msime::i18n::trw(msime::i18n::StringId::settings_tools_s_d1ca0b23),
                             "utility.jianpin_mode"));
    page.AddSection(centered(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_a75b91d7),
                             msime::i18n::trw(msime::i18n::StringId::settings_tools_s_ba0571db), "utility.y_mode"));
    page.AddSection(centered(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_161f5c88),
                             msime::i18n::trw(msime::i18n::StringId::settings_tools_s_0a96ab10), "utility.r_mode"));
    page.AddSection(centered(msime::i18n::trw(msime::i18n::StringId::settings_tools_s_91015dc9),
                             msime::i18n::trw(msime::i18n::StringId::settings_tools_s_4c1c08c6), "utility.v_mode"));

    struct Holder : msimeui::Container
    {
        Holder(VisualPtr child, std::shared_ptr<DictionaryPanel> panel)
            : msimeui::Container(std::move(child)), panel_(std::move(panel))
        {
        }
        std::shared_ptr<DictionaryPanel> panel_;
    };
    return std::make_shared<Holder>(page.Build(), panel);
}
} // namespace native_settings

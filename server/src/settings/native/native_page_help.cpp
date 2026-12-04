#include "settings/native/native_page_help_widgets.h"
#include "msime_i18n/i18n.h"

// partials/help-settings.html + modules/help-settings.ts. The default-IME, input method icon,
// game-compat and proxy blocks that used to follow the document now live on the advanced page
// (native_page_advanced.cpp).
namespace native_settings
{
namespace
{
TextStyle HelpParagraphStyle()
{
    // .help-simple-document p: 13px, line-height 1.8, --text-secondary
    return DocStyle(13.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.8f, true);
}

} // namespace

VisualPtr BuildHelpPage(PageContext &context)
{
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_help));
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };
    const auto secondary = []() { return CurrentPalette().textSecondary; };

    // .help-document.help-simple-document: padding 24px 28px 26px.
    {
        auto doc = std::make_shared<Column>(0.0f);
        const auto paragraph = [&](std::vector<RichParagraph::Run> runs, float marginTop) {
            auto p = std::make_shared<RichParagraph>(std::move(runs), HelpParagraphStyle(), secondary, openUrl);
            p->SetMaxWidth(780.0f);
            p->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            p->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
            doc->Add(p);
        };
        paragraph({{msime::i18n::trw(msime::i18n::StringId::settings_help_s_7c5a992f), {}}}, 0.0f);
        paragraph({{msime::i18n::trw(msime::i18n::StringId::settings_help_s_fb0c8254), {}},
                   {L"Wiki", "https://github.com/metasequoiaime/msime-windows/wiki"},
                   {msime::i18n::trw(msime::i18n::StringId::settings_help_s_41597400), {}},
                   {msime::i18n::trw(msime::i18n::StringId::settings_help_s_6a881e45),
                    "https://github.com/metasequoiaime/msime-windows/wiki/FAQ"},
                   {L"。", {}}},
                  0.0f);
        const auto section = [&](const wchar_t *title, std::vector<const wchar_t *> texts) {
            auto heading = MakeTitle(title);
            heading->SetMargin({0.0f, 28.0f, 0.0f, 0.0f});
            doc->Add(heading);
            for (const wchar_t *text : texts)
                paragraph({{text, {}}}, 8.0f);
        };
        section(msime::i18n::trw(msime::i18n::StringId::settings_help_s_977b3e5a),
                {msime::i18n::trw(msime::i18n::StringId::settings_help_s_5e3c1914)});
        section(msime::i18n::trw(msime::i18n::StringId::settings_help_s_2801af42),
                {msime::i18n::trw(msime::i18n::StringId::settings_help_s_9312db57),
                 msime::i18n::trw(msime::i18n::StringId::settings_help_s_f3c60b2b),
                 msime::i18n::trw(msime::i18n::StringId::settings_help_s_cc3f9536)});
        auto card = std::make_shared<PaddedSection>(doc, Thickness{28.0f, 24.0f, 28.0f, 26.0f});
        // .default-ime-section { margin-top: 24px } collapses with the 18px below.
        page.AddRaw(card, 24.0f);
    }

    return page.Build();
}
} // namespace native_settings

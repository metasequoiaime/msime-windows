#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_icons.h"

// The help page of msime-design: a hero card with the two documentation links, a quick-start card
// and a list of the basic features, then the closing line that points to the feedback page. The
// default-IME, input method icon, game-compat and proxy blocks that used to follow the document now
// live on the advanced page (native_page_advanced.cpp).
namespace native_settings
{
namespace
{
// <Text variant="body-2" weight="medium"> over <Text variant="body-2" color="neutral-faded">.
std::shared_ptr<Column> TitleOverText(const std::wstring &title, VisualPtr text, float gap)
{
    auto column = std::make_shared<Column>(gap);
    auto heading = MakeLabel(title, DocStyle(kFontBody, kWeightMedium), TextRole::Primary);
    column->Add(heading);
    column->Add(std::move(text));
    return column;
}

// <Text variant="body-1" weight="bold">, the heading of a `.help-section`.
std::shared_ptr<Label> SectionHeading(const std::wstring &title)
{
    auto heading = MakeLabel(title, DocStyle(kFontSectionTitle, kWeightBold), TextRole::Primary);
    IndexSettingTitle(heading, title);
    return heading;
}
} // namespace

VisualPtr BuildHelpPage(PageContext &context)
{
    PageBuilder page(L"帮助");
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };
    const Thickness cardPadding = {24.0f, 20.0f, 24.0f, 20.0f};

    // `.help-hero`: the hero text, then the resource grid 16px below.
    {
        auto hero = std::make_shared<Column>(16.0f);
        hero->Add(MakeDocHeroBody(L"帮助与文档", L"水杉输入法",
                                  L"水杉输入法是一款 Windows 平台的中文输入法。目前支持 Windows 11 / Windows 10。",
                                  1.7f));
        struct Resource
        {
            std::string_view icon;
            const wchar_t *title;
            const wchar_t *description;
            const char *url;
        };
        const Resource resources[] = {
            {icons::doc::kBookText, L"使用文档 Wiki", L"安装、配置与功能说明",
             "https://github.com/metasequoiaime/msime-windows/wiki"},
            {icons::doc::kCircleHelp, L"常见问题（FAQ）", L"常见故障与使用疑问",
             "https://github.com/metasequoiaime/msime-windows/wiki/FAQ"},
        };
        auto grid = std::make_shared<DocGrid>(220.0f, 10.0f);
        for (const Resource &resource : resources)
        {
            auto body = std::make_shared<Column>(1.0f);
            auto title = MakeLabel(resource.title, DocStyle(kFontBody, kWeightMedium), TextRole::Primary);
            IndexSettingTitle(title, resource.title, resource.description);
            body->Add(title);
            body->Add(MakeLabel(resource.description, CaptionStyle(), TextRole::Muted));
            DocRow::Look look;
            look.paddingX = 12.0f;
            look.paddingY = 11.0f;
            look.minHeight = 0.0f;
            look.gap = 12.0f;
            look.arrow = true;
            look.boxed = true;
            auto row = std::make_shared<DocRow>(std::make_shared<DocIconTile>(resource.icon), body, nullptr, look);
            const std::string url = resource.url;
            row->SetOnClick([openUrl, url]() { openUrl(url); });
            grid->Add(row);
        }
        hero->Add(grid);
        page.AddRaw(std::make_shared<PaddedSection>(hero, cardPadding));
    }

    // 快速上手
    {
        auto section = std::make_shared<Column>(8.0f);
        section->Add(SectionHeading(L"快速上手"));
        section->Add(std::make_shared<DocText>(
            std::vector<DocText::Run>{{L"安装输入法后，可以使用 ", DocText::Kind::Plain},
                                      {L"Win", DocText::Kind::Kbd},
                                      {L"+", DocText::Kind::KbdSep},
                                      {L"Space", DocText::Kind::Kbd},
                                      {L" 快捷键切换到「水杉」。默认是全拼输入法。", DocText::Kind::Plain}},
            kFontBody, 1.8f, TextRole::Muted));
        page.AddRaw(std::make_shared<PaddedSection>(section, cardPadding));
    }

    // 基本功能: `.help-feature-list`, 4px under the heading; features 11px apart above and below,
    // a divider between them.
    {
        auto section = std::make_shared<Column>(8.0f);
        section->Add(SectionHeading(L"基本功能"));
        struct Feature
        {
            std::string_view icon;
            const wchar_t *title;
            std::vector<DocText::Run> text;
        };
        const Feature features[] = {
            {icons::doc::kKeyboard,
             L"输入方案",
             {{L"支持全拼、双拼和五笔，可在设置窗口的「输入」页切换方案；全拼和双拼均支持辅助码。"}}},
            {icons::doc::kHash,
             L"辅助码",
             {{L"辅助码方案支持自然码、蓝天小雨点、首右 2.0、首右 "
               L"plus、小鹤和拼音加加，也可以把辅助码文件放进数据目录下的"
               L" "},
              {L"helpcodes\\custom", DocText::Kind::Code},
              {L" 文件夹导入。可在「辅助码」页开关和切换；打字时，全拼用大写字母唤起单码和双码辅助，双拼默认单码辅助，"
               L"第二个码为大写字母时使用完整双码筛选。"}}},
            {icons::doc::kSparkles,
             L"语音与 AI",
             {{L"语音识别和 AI 联想需要自行填入 API 和 token。内测期间默认使用开发者个人的 API 和 "
               L"token，仅供测试使用。云联想目前支持谷歌云接口，请用户注意网络问题，需要时可在「高级」页设置网络代理"
               L"。"}}},
        };
        auto list = std::make_shared<Column>(0.0f);
        list->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        bool first = true;
        for (const Feature &feature : features)
        {
            auto body = TitleOverText(feature.title,
                                      std::make_shared<DocText>(feature.text, kFontBody, 1.7f, TextRole::Muted), 2.0f);
            std::wstring plain;
            for (const DocText::Run &run : feature.text)
                plain += run.text;
            IndexSettingTitle(body, feature.title, plain);
            DocRow::Look look;
            look.paddingX = 0.0f;
            look.paddingY = 11.0f;
            look.minHeight = 0.0f;
            look.gap = 12.0f;
            look.alignTop = true;
            look.divider = !first;
            list->Add(std::make_shared<DocRow>(std::make_shared<DocIconTile>(feature.icon), body, nullptr, look));
            first = false;
        }
        section->Add(list);
        page.AddRaw(std::make_shared<PaddedSection>(section, cardPadding));
    }

    // The closing caption-1 line, centered, padding 4px 0 8px.
    {
        TextStyle style = CaptionStyle();
        style.wrap = true;
        style.align = DWRITE_TEXT_ALIGNMENT_CENTER;
        auto note = MakeLabel(L"更多功能欢迎自由探索～ 没有找到答案？可以前往「反馈」页通过 GitHub、QQ 或 Telegram "
                              L"联系我们。",
                              style, TextRole::Muted);
        note->SetMargin({0.0f, 4.0f, 0.0f, 8.0f});
        page.AddRaw(note);
    }

    return page.Build();
}
} // namespace native_settings

#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_icons.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

// The feedback page of msime-design: a hero card, one card listing the GitHub / QQ / Telegram
// channels, and the note on what to attach to a report.
namespace native_settings
{
namespace
{
// The channel detail: caption-1 in the mono font, single line with ellipsis. A link shows
// foreground-neutral and an underline while hovered.
class MonoLine : public msimeui::Visual
{
  public:
    MonoLine(std::wstring text, std::function<void()> onClick) : onClick_(std::move(onClick))
    {
        layout_.Set(std::move(text), MonoStyle(kFontCaption));
    }
    SizeF Measure(const SizeF &availableSize) override
    {
        return {availableSize.width, LineHeight(MonoStyle(kFontCaption))};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const bool hot = hovered_ && onClick_;
        IDWriteTextLayout *layout = layout_.Get(bounds_.width);
        if (!layout)
            return;
        const DWRITE_TEXT_RANGE all = {0, static_cast<UINT32>(layout_.Text().size())};
        layout->SetUnderline(hot ? TRUE : FALSE, all);
        // text-overflow: ellipsis
        layout->SetMaxWidth(std::max(bounds_.width, 1.0f));
        if (!trimmed_)
        {
            DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            IDWriteInlineObject *sign = nullptr;
            if (SUCCEEDED(DWriteFactory()->CreateEllipsisTrimmingSign(layout, &sign)))
            {
                layout->SetTrimming(&trimming, sign);
                sign->Release();
            }
            trimmed_ = true;
        }
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        target->PushAxisAlignedClip(ToD2D(bounds_), D2D1_ANTIALIAS_MODE_ALIASED);
        layout_.Draw(dr, {bounds_.x, bounds_.y}, hot ? p.fgNeutral : p.fgNeutralFaded, bounds_.width);
        target->PopAxisAlignedClip();
    }
    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = onClick_ && window_ && HitTest(window_->ClientPixelsToDips(point));
        return pressed_;
    }
    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (window_ && HitTest(window_->ClientPixelsToDips(point)) && onClick_)
        {
            // A handler may tear down the visual that owns onClick_ while it runs.
            const auto handler = onClick_;
            handler();
        }
        return true;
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
    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    TextLayout layout_;
    std::function<void()> onClick_;
    bool hovered_ = false;
    bool pressed_ = false;
    bool trimmed_ = false;
};

// <Button variant="outline" size="small">
CssButton::Style FeedbackActionStyle()
{
    CssButton::Style style;
    style.compact = true;
    return style;
}

// `.feedback-brand`: a 42px tile, radius 10, hairline border, the 22px mark (QQ's color logo is 27px
// tall).
std::shared_ptr<DocIconTile> BrandTile(const std::string &brand)
{
    DocIconTile::Look look;
    look.size = 42.0f;
    look.radius = 10.0f;
    look.iconWidth = 22.0f;
    look.iconHeight = 22.0f;
    look.border = true;
    if (brand == "qq")
    {
        look.ink = DocIconTile::Ink::Original;
        look.iconHeight = 27.0f;
        look.iconWidth = 27.0f * icons::doc::kQqAspect;
        return std::make_shared<DocIconTile>(icons::doc::kQq, look);
    }
    if (brand == "telegram")
    {
        look.ink = DocIconTile::Ink::Fixed;
        look.color = D2D1::ColorF(0x229ed9);
        return std::make_shared<DocIconTile>(icons::doc::kTelegram, look);
    }
    look.ink = DocIconTile::Ink::Neutral;
    return std::make_shared<DocIconTile>(icons::doc::kGitHub, look);
}
} // namespace

VisualPtr BuildFeedbackPage(PageContext &context)
{
    PageBuilder page(L"反馈");
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };

    page.AddRaw(std::make_shared<PaddedSection>(
        MakeDocHeroBody(L"反馈与交流", L"告诉我们你的想法", L"遇到问题或有功能建议时，可以通过以下渠道提交和交流。"),
        Thickness{24.0f, 20.0f, 24.0f, 20.0f}));

    struct Channel
    {
        const char *brand;
        const wchar_t *title;
        const wchar_t *text;
        const wchar_t *detail;
        const char *url;
        const wchar_t *action;
        const char *copy;
    };
    const Channel channels[] = {
        {"github", L"GitHub Issues", L"适合提交可复现的问题、功能建议和开发讨论。",
         L"github.com/metasequoiaime/MSIME-Windows/issues", "https://github.com/metasequoiaime/MSIME-Windows/issues",
         L"查看 Issues", nullptr},
        {"qq", L"QQ 交流群", L"适合中文用户进行日常交流、测试反馈和使用讨论。", L"群号：829919142", nullptr,
         L"复制群号", "829919142"},
        {"telegram", L"Telegram 群组", L"面向国际用户和开发者的即时讨论频道。", L"t.me/msimegroup",
         "https://t.me/msimegroup", L"打开群组", nullptr},
    };
    auto list = std::make_shared<Column>(0.0f);
    for (size_t i = 0; i < std::size(channels); ++i)
    {
        const Channel &channel = channels[i];
        // `.feedback-body`, gap 2: body-2 medium title, body-2 faded text (1.6), caption-1 mono detail.
        auto body = std::make_shared<Column>(2.0f);
        auto title = MakeLabel(channel.title, DocStyle(kFontBody, kWeightMedium), TextRole::Primary);
        IndexSettingTitle(title, channel.title, channel.text);
        body->Add(title);
        body->Add(MakeLabel(channel.text, DocStyle(kFontBody, kWeightRegular, 1.6f, true), TextRole::Muted));
        std::function<void()> linkClick;
        if (channel.url)
        {
            const std::string url = channel.url;
            linkClick = [openUrl, url]() { openUrl(url); };
        }
        body->Add(std::make_shared<MonoLine>(channel.detail, linkClick));

        auto action = std::make_shared<CssButton>(channel.action, FeedbackActionStyle());
        if (channel.copy)
        {
            const std::string copy = channel.copy;
            const std::wstring label = channel.action;
            std::weak_ptr<CssButton> weak = action;
            HWND hwnd = context.host.Hwnd();
            auto timer = std::make_shared<std::unique_ptr<UiTimer>>();
            action->SetOnClick([model, copy, label, weak, hwnd, timer]() {
                model->Post("copyText", Json(copy));
                if (auto button = weak.lock())
                    button->SetText(L"已复制");
                *timer = std::make_unique<UiTimer>(hwnd, 1600, [weak, label, timer]() {
                    if (auto button = weak.lock())
                        button->SetText(label);
                    // One shot; the running tick is a copy, so the timer can go now.
                    timer->reset();
                });
            });
        }
        else
        {
            action->SetOnClick(linkClick);
        }

        // `.feedback-row`: padding 14px 20px, the inner row centered with a 16px gap.
        DocRow::Look look;
        look.minHeight = 0.0f;
        look.divider = i > 0;
        list->Add(std::make_shared<DocRow>(BrandTile(channel.brand), body, action, look));
    }
    page.AddRaw(std::make_shared<PaddedSection>(list, Thickness{0.0f, 0.0f, 0.0f, 0.0f}));

    // `.doc-note`: neutral-faded card without the shadow; info tile, then the medium title over the
    // faded text (1.6), 12px apart, padding 14px 16px.
    {
        auto body = std::make_shared<Column>(2.0f);
        body->Add(MakeLabel(L"提交问题时建议附上", DocStyle(kFontBody, kWeightMedium), TextRole::Primary));
        body->Add(MakeLabel(L"系统版本、输入方案、复现步骤、相关截图，以及 Debug 输出中的关键日志。",
                            DocStyle(kFontBody, kWeightRegular, 1.6f, true), TextRole::Muted));
        DocRow::Look look;
        look.paddingX = 16.0f;
        look.paddingY = 14.0f;
        look.minHeight = 0.0f;
        look.gap = 12.0f;
        look.alignTop = true;
        page.AddRaw(std::make_shared<DocNoteCard>(
            std::make_shared<DocRow>(std::make_shared<DocIconTile>(icons::doc::kInfo), body, nullptr, look)));
    }
    return page.Build();
}
} // namespace native_settings

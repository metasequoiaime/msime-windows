#include "settings/native/native_page_dictionary_panel.h"
#include "msime_i18n/i18n.h"
#include "settings/foreign_dictionary.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <algorithm>
#include <iterator>

// partials/dict.html + modules/dict.ts + styles/modules/dict.css
namespace native_settings
{
namespace
{
// `.dict-tabs`: padding 14px 18px 0, gap 4px, bottom border; `.dict-tab`: padding 11px 20px,
// 15px system font (a <button>), 2px accent underline when active.
class DictTabs : public msimeui::Visual
{
  public:
    using SelectHandler = std::function<void(size_t index)>;

    explicit DictTabs(std::vector<std::wstring> labels) : labels_(std::move(labels))
    {
    }

    void SetOnSelect(SelectHandler handler)
    {
        onSelect_ = std::move(handler);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        return {availableSize.width, 14.0f + 11.0f + TabLineHeight() + 11.0f + 2.0f + CssBorder()};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const float border = CssBorder();
        FillRect(dr, {bounds_.x, bounds_.y + bounds_.height - border, bounds_.width, border}, p.border);
        for (size_t i = 0; i < labels_.size(); ++i)
        {
            const RectF tab = TabRect(i);
            const bool active = i == selected_;
            // Chrome sits the system font lower in its line box than DirectWrite does.
            DrawTextInRect(dr, labels_[i], TabStyle(), {tab.x, tab.y + 1.33f, tab.width, tab.height - 2.0f},
                           active ? p.text : p.textMuted, true);
            if (active)
                FillRect(dr, {tab.x, tab.y + tab.height - 2.0f, tab.width, 2.0f}, p.accent);
        }
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = HitTab(point);
        return pressed_ != labels_.size();
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        const size_t hit = HitTab(point);
        const bool clicked = hit == pressed_ && hit < labels_.size();
        pressed_ = labels_.size();
        if (clicked && hit != selected_)
        {
            selected_ = hit;
            InvalidateVisual();
            if (onSelect_)
            {
                const auto handler = onSelect_;
                handler(hit);
            }
        }
        return true;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, IDC_HAND);
    }

  private:
    // Chrome lays the 15px system font out in a ~21.3px line, a little taller than
    // DirectWrite's natural line (measured against the former web page).
    static float TabLineHeight()
    {
        return std::max(LineHeight(TabStyle()), 21.33f);
    }

    static TextStyle TabStyle()
    {
        TextStyle style = ControlStyle();
        style.size = kFontSectionTitle;
        return style;
    }

    RectF TabRect(size_t index) const
    {
        float x = bounds_.x + 18.0f;
        for (size_t i = 0; i < index; ++i)
            x += MeasureTextWidth(labels_[i], TabStyle()) + 40.0f + 4.0f;
        const float width = MeasureTextWidth(labels_[index], TabStyle()) + 40.0f;
        return {x, bounds_.y + 14.0f, width, bounds_.height - 14.0f - CssBorder()};
    }

    size_t HitTab(const POINT &point) const
    {
        if (!window_)
            return labels_.size();
        const PointF dip = window_->ClientPixelsToDips(point);
        for (size_t i = 0; i < labels_.size(); ++i)
        {
            if (Contains(TabRect(i), dip))
                return i;
        }
        return labels_.size();
    }

    std::vector<std::wstring> labels_;
    size_t selected_ = 0;
    size_t pressed_ = 3;
    SelectHandler onSelect_;
};

// `.dict-export-row`: label and button, min-height 62px, divider on top.
class ExportRow : public msimeui::Container
{
  public:
    ExportRow(VisualPtr content, float minHeight, bool topBorder)
        : msimeui::Container(std::move(content)), minHeight_(minHeight), topBorder_(topBorder)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float border = topBorder_ ? CssBorder() : 0.0f;
        const SizeF size = child_ ? child_->MeasureInLayout(availableSize) : SizeF{};
        return {availableSize.width, std::max(minHeight_, size.height + border)};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float border = topBorder_ ? CssBorder() : 0.0f;
        if (!child_)
            return;
        // align-items: center inside the min-height.
        const float height = child_->MeasureInLayout({finalRect.width, finalRect.height - border}).height;
        const float top = finalRect.y + border + std::max(0.0f, (finalRect.height - border - height) * 0.5f);
        child_->ArrangeInLayout({finalRect.x, top, finalRect.width, height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (topBorder_)
            FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    float minHeight_ = 62.0f;
    bool topBorder_ = true;
};

// 种子词库工具栏：控件统一高度（与 .dict-button 的 34 一致）和控件间距。
constexpr float kSeedControlHeight = 34.0f;
constexpr float kSeedGap = 8.0f;

class SeedDictionaryManager : public std::enable_shared_from_this<SeedDictionaryManager>
{
  public:
    SeedDictionaryManager(PageContext &context, std::shared_ptr<DictionaryPanel> entries)
        : context_(context), entries_(std::move(entries))
    {
        Dropdown::Options options;
        options.minWidth = 200.0f;
        options.menuAlignLeft = true;
        options.compact = true;
        options.checkSelected = true;
        sources_ = std::make_shared<Dropdown>(std::vector<DropdownOption>{}, options);
        sources_->SetOnChanged([this](size_t, const DropdownOption &) { SelectSource(); });
        toggle_ = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_d989e551),
                                           ButtonKind::Neutral);
        toggle_->SetOnClick([this]() {
            const Source *source = Selected();
            if (source != nullptr)
                Post("setSourceEnabled", {{"sourceId", source->id}, {"enabled", !source->enabled}});
        });
        remove_ = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5be9cbfa),
                                           ButtonKind::Neutral);
        remove_->SetOnClick([this]() {
            if (Selected() == nullptr)
                return;
            const Source source = *Selected();
            context_.host.Confirm(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_8d399102)) +
                                      Widen(source.name) +
                                      std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5ec00a0e)),
                                  [weak = weak_from_this(), source](bool confirmed) {
                                      if (confirmed)
                                          if (const auto manager = weak.lock())
                                              manager->Post("deleteSource", {{"sourceId", source.id}});
                                  });
        });
        SyncButtons();
    }

    VisualPtr Build()
    {
        context_.OnMessage("dictionaryResponse", [weak = weak_from_this()](const Json &message) {
            if (const auto manager = weak.lock())
                manager->OnResponse(message);
        });
        // 卡片本身不留内边距，和上面的内置词库卡片一样：文字与控件统一缩进 22，表格通栏。
        // 上半是「导入」，一条分隔线下面是「管理」：选来源、启停、删除，表格的勾选与编辑。
        // 工具栏里的下拉框、输入框和按钮一律 34 高，字号 14，间距 8。
        auto body = std::make_shared<Column>(0.0f);

        auto intro = std::make_shared<Column>(0.0f);
        intro->SetPadding({22.0f, 18.0f, 22.0f, 16.0f});
        intro->Add(MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_6ef6a62e),
                             msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5c8d2575)));
        auto description = MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_9cf8fecd));
        description->SetMargin({0.0f, 4.0f, 0.0f, 12.0f});
        intro->Add(description);

        std::vector<DropdownOption> options;
        for (const auto &format : ForeignDictionary::Formats())
            options.push_back({format.label(), format.id});
        Dropdown::Options settings;
        settings.minWidth = 200.0f;
        settings.menuAlignLeft = true;
        settings.checkSelected = true;
        formats_ = std::make_shared<Dropdown>(std::move(options), settings);
        formats_->SetSelectedIndex(0);
        name_ = std::make_shared<DictInput>(kFontBody,
                                            msime::i18n::trw(msime::i18n::StringId::settings_dict_s_fac15ae5));
        name_->SetHeight(kSeedControlHeight);
        const auto importFile = [this]() {
            if (entries_)
                entries_->ImportForeign(formats_->GetValue(), Narrow(name_->GetText()));
        };
        // 名称框里按 Enter 等于点导入。
        name_->SetOnSubmit(importFile);
        auto import = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_60e2bcad),
                                               ButtonKind::Primary);
        import->SetMinWidth(68.0f);
        import->SetOnClick(importFile);
        // 不换行：Row 换行时不分配 grow，输入框就撑不满。两侧定宽控件加起来不到 300，最窄的窗口也放得下。
        auto importRow = std::make_shared<Row>(kSeedGap);
        importRow->SetAlign(Row::Align::Stretch);
        importRow->Add(formats_);
        importRow->Add(name_, 1.0f);
        importRow->Add(import);
        intro->Add(importRow);
        body->Add(intro);

        body->Add(std::make_shared<Divider>(Divider::Kind::Option));

        // .dict-toolbar 的上下留白（20 / 10）在这里收成 14 / 10：上面已经有分隔线隔开。
        // 「删除选中」在表格上方的说明那一行（见 DictionaryPanel::AddTo），这一行只管整个词库。
        auto sourceRow = std::make_shared<Row>(kSeedGap);
        sourceRow->SetAlign(Row::Align::Stretch);
        sourceRow->SetPadding({22.0f, 14.0f, 22.0f, 12.0f});
        sourceRow->Add(sources_, 1.0f);
        sourceRow->Add(toggle_);
        sourceRow->Add(remove_);
        body->Add(sourceRow);
        entries_->AddTo(*body);
        return body;
    }

    void Load()
    {
        if (loaded_)
            return;
        loaded_ = true;
        RequestSources();
    }

  private:
    struct Source
    {
        std::string id;
        std::string name;
        bool enabled = false;
        size_t entryCount = 0;
    };

    const Source *Selected() const
    {
        const auto found = std::find_if(items_.begin(), items_.end(),
                                        [this](const Source &source) { return source.id == selectedId_; });
        return found == items_.end() ? nullptr : &*found;
    }

    void SelectSource()
    {
        selectedId_ = sources_->GetValue();
        entries_->SetSourceId(selectedId_);
        SyncButtons();
    }

    void SyncButtons()
    {
        const Source *source = Selected();
        toggle_->SetDisabled(source == nullptr);
        remove_->SetDisabled(source == nullptr);
        if (source != nullptr)
            toggle_->SetText(source->enabled ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_d989e551)
                                             : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_d4e9ca3d));
    }

    void Post(const std::string &action, Json data)
    {
        const std::string requestId = "seeds-" + std::to_string(++counter_);
        pending_[requestId] = action;
        data["requestId"] = requestId;
        data["dictionary"] = "seeds";
        data["action"] = action;
        context_.model.Post("dictionaryRequest", std::move(data));
    }

    void RequestSources()
    {
        Post("listSources", {});
    }

    void OnResponse(const Json &message)
    {
        const std::string requestId = message.value("requestId", std::string());
        const auto found = pending_.find(requestId);
        if (found == pending_.end())
        {
            // 词条面板的写操作：导入新建了来源，删改改变了条数，都要重新列来源。
            const std::string action = message.value("action", std::string());
            if (requestId.rfind("seed-", 0) == 0 && message.value("ok", false) &&
                (action == "importForeign" || action == "update" || action == "delete" || action == "deleteMany"))
            {
                if (action == "importForeign")
                    name_->SetText(L"");
                RequestSources();
            }
            return;
        }
        const std::string action = found->second;
        pending_.erase(found);
        if (!message.value("ok", false))
        {
            if (action != "listSources")
                context_.host.ShowToast(
                    Widen(message.value("message",
                                        std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_09e424b5)))),
                    false);
            return;
        }
        if (action != "listSources")
        {
            context_.host.ShowToast(
                Widen(message.value("message",
                                    std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_3c5be5f2)))),
                true);
            if (action == "deleteSource")
                selectedId_.clear();
            RequestSources();
            return;
        }
        items_.clear();
        std::vector<DropdownOption> options;
        if (message.contains("sources") && message["sources"].is_array())
        {
            for (const auto &object : message["sources"])
            {
                Source source;
                source.id = object.value("id", std::string());
                source.name = object.value("name", std::string());
                source.enabled = object.value("enabled", false);
                source.entryCount = object.value("entryCount", uint64_t{0});
                options.push_back(
                    {Widen(source.name) + L"（" + std::to_wstring(source.entryCount) +
                         std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_a24de91a)) +
                         (source.enabled ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_25d28431)
                                         : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_6c7dcbb7)) +
                         L"）",
                     source.id});
                items_.push_back(std::move(source));
            }
        }
        if (std::none_of(items_.begin(), items_.end(),
                         [this](const Source &source) { return source.id == selectedId_; }))
            selectedId_ = items_.empty() ? std::string{} : items_.front().id;
        sources_->SetOptions(std::move(options));
        sources_->SetValue(selectedId_);
        entries_->SetSourceId(selectedId_);
        SyncButtons();
    }

    PageContext &context_;
    std::shared_ptr<DictionaryPanel> entries_;
    std::shared_ptr<Dropdown> formats_;
    std::shared_ptr<DictInput> name_;
    std::shared_ptr<Dropdown> sources_;
    std::shared_ptr<Button> toggle_;
    std::shared_ptr<Button> remove_;
    std::vector<Source> items_;
    std::string selectedId_;
    std::map<std::string, std::string> pending_;
    uint64_t counter_ = 0;
    bool loaded_ = false;
};
} // namespace

VisualPtr MakeExportRow(const std::wstring &label, std::function<void()> onExport, float minHeight, bool topBorder)
{
    auto row = std::make_shared<Row>(18.0f);
    row->SetJustify(Row::Justify::SpaceBetween);
    TextStyle style;
    style.size = kFontDefault;
    row->Add(std::make_shared<Label>(label, style), 1.0f);
    auto button = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_18889679),
                                           ButtonKind::Primary);
    button->SetMinWidth(68.0f);
    button->SetOnClick(std::move(onExport));
    row->Add(button);
    return std::make_shared<ExportRow>(row, minHeight, topBorder);
}

VisualPtr BuildDictionaryPage(PageContext &context)
{
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_dict));
    auto panel = std::make_shared<DictionaryPanel>(context, DictionaryPanel::Kind::Dictionary);

    // .dict-card
    auto cardBody = std::make_shared<Column>(0.0f);
    auto tabs = std::make_shared<DictTabs>(
        std::vector<std::wstring>{msime::i18n::trw(msime::i18n::StringId::settings_dict_s_3a4e8335),
                                  msime::i18n::trw(msime::i18n::StringId::settings_dict_s_03700c76),
                                  msime::i18n::trw(msime::i18n::StringId::settings_dict_s_4f550070),
                                  msime::i18n::trw(msime::i18n::StringId::settings_dict_s_46cad4fd)});
    cardBody->Add(tabs);
    panel->AddTo(*cardBody);
    auto card = std::make_shared<PageCard>(cardBody, PageCard::Style::DictCard, Thickness{});
    page.AddRaw(card, 18.0f);

    // .dict-hans-import-section
    TextStyle hansStyle = SectionTitleStyle();
    hansStyle.lineHeight = 1.45f;
    hansStyle.wrap = true;
    auto hansTitle =
        std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_e226eeca), hansStyle);
    IndexSettingTitle(hansTitle, msime::i18n::trw(msime::i18n::StringId::settings_dict_s_e226eeca));
    auto hansButton = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_60e2bcad),
                                               ButtonKind::Primary);
    hansButton->SetMinWidth(68.0f);
    hansButton->SetOnClick([panel]() { panel->Import("importHans"); });
    auto hansRow = std::make_shared<Row>(10.0f);
    hansRow->Add(hansTitle, 1.0f);
    hansRow->Add(hansButton);
    auto hansCard =
        std::make_shared<PageCard>(hansRow, PageCard::Style::Section, Thickness{24.0f, 20.0f, 24.0f, 20.0f});
    hansCard->SetMargin({0.0f, 0.0f, 0.0f, 18.0f});
    auto hans = std::make_shared<Hideable>(hansCard);
    page.AddRaw(hans, 0.0f);

    // 五笔标签页管理「输入」页选的那一版码表（86 / 98 / 新世纪）：三版共用一个标签，词库 id 随配置走。
    SettingsModel *model = &context.model;
    const auto wubiDictionary = [model]() { return WubiDictionaryId(model->GetString("input.wubi_schema")); };
    tabs->SetOnSelect([panel, wubiDictionary](size_t index) {
        static const char *const kDictionaries[] = {"quanpin", "wubi", "english", "latin"};
        const std::string dictionary = kDictionaries[std::min<size_t>(index, std::size(kDictionaries) - 1)];
        panel->SetDictionary(dictionary == "wubi" ? wubiDictionary() : dictionary);
    });
    std::weak_ptr<DictionaryPanel> weakPanel = panel;
    context.OnConfig([weakPanel, wubiDictionary]() {
        // 在五笔标签页上时换了码表版本，跟着换到那一版的表。
        auto locked = weakPanel.lock();
        if (locked && IsWubiDictionaryId(locked->Dictionary()) && locked->Dictionary() != wubiDictionary())
            locked->SetDictionary(wubiDictionary());
    });
    panel->SetOnModeChanged([weakPanel, hans, hansTitle]() {
        auto locked = weakPanel.lock();
        if (!locked)
            return;
        // 纯汉字导入按当前标签页出码；英文词库收不了纯汉字，整块隐藏。字母词页换成按词导入、自动注音。
        const std::string &dictionary = locked->Dictionary();
        hans->SetVisible(dictionary != "english");
        hansTitle->SetText(dictionary == "quanpin" ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_e226eeca)
                           : dictionary == "latin"
                               ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_0091f1a4)
                               : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_268d5913)) +
                                     WubiDictionaryLabel(dictionary));
    });

    auto seedEntries = std::make_shared<DictionaryPanel>(context, DictionaryPanel::Kind::Seed);
    auto seeds = std::make_shared<SeedDictionaryManager>(context, seedEntries);
    auto seedCard = std::make_shared<PageCard>(seeds->Build(), PageCard::Style::DictCard, Thickness{});
    struct SeedHolder : msimeui::Container
    {
        SeedHolder(VisualPtr child, std::shared_ptr<SeedDictionaryManager> manager)
            : msimeui::Container(std::move(child)), manager_(std::move(manager))
        {
        }
        void Attach(msimeui::Window *window) override
        {
            msimeui::Container::Attach(window);
            manager_->Load();
        }
        std::shared_ptr<SeedDictionaryManager> manager_;
    };
    page.AddRaw(std::make_shared<SeedHolder>(seedCard, seeds), 18.0f);

    // .dict-export-section: padding-top 18px, padding-bottom 0.
    auto exportBody = std::make_shared<Column>(0.0f);
    auto exportTitle = MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_a00728b4));
    exportTitle->SetMargin({0.0f, 0.0f, 0.0f, 14.0f});
    exportBody->Add(exportTitle);
    exportBody->Add(MakeExportRow(
        msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2a5d6719), [panel]() { panel->Export("quanpin"); },
        62.0f, true));
    // 三版五笔的用户词各记各的，各导各的；86 沿用原来的词库 id 和文件名。
    exportBody->Add(MakeExportRow(
        msime::i18n::trw(msime::i18n::StringId::settings_dict_s_e5cb76bc), [panel]() { panel->Export("wubi"); }, 62.0f,
        true));
    exportBody->Add(MakeExportRow(
        msime::i18n::trw(msime::i18n::StringId::settings_dict_s_ddab7975), [panel]() { panel->Export("wubi98"); },
        62.0f, true));
    exportBody->Add(MakeExportRow(
        msime::i18n::trw(msime::i18n::StringId::settings_dict_s_6ba38f9d), [panel]() { panel->Export("wubixsj"); },
        62.0f, true));
    exportBody->Add(MakeExportRow(
        msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b800b920), [panel]() { panel->Export("english"); },
        62.0f, true));
    exportBody->Add(MakeExportRow(
        msime::i18n::trw(msime::i18n::StringId::settings_dict_s_bc04d823), [panel]() { panel->Export("latin"); }, 62.0f,
        true));
    page.AddRaw(std::make_shared<PageCard>(exportBody, PageCard::Style::Section, Thickness{24.0f, 18.0f, 24.0f, 0.0f}),
                18.0f);

    // The panel lives as long as the page; the page visual keeps it alive through the
    // callbacks above, which hold it by value.
    auto content = page.Build();
    struct Holder : msimeui::Container
    {
        Holder(VisualPtr child, std::shared_ptr<DictionaryPanel> panel)
            : msimeui::Container(std::move(child)), panel_(std::move(panel))
        {
        }
        std::shared_ptr<DictionaryPanel> panel_;
    };
    return std::make_shared<Holder>(content, panel);
}
} // namespace native_settings

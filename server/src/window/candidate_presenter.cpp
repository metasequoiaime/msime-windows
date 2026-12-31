#include "window/candidate_presenter.h"

#include "config/ime_config.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "global/globals.h"
#include "ipc/candidate_translation_policy.h"
#include "ipc/event_listener.h"
#include "ipc/ipc.h"
#include "log/candidate_diag_log.h"
#include "skin/candidate_skin_catalog.h"
#include "window/candidate_click_through.h"
#include "window/candidate_skin_layers.h"
#include "window/candidate_menu_placement.h"
#include "window/candidate_present.h"
#include "window/candidate_skin_overlay.h"
#include "utils/common_utils.h"
#include "utils/dr_dict_dock.h"
#include "utils/dr_dict_lookup.h"
#include "utils/ime_utils.h"
#include "typing/published_composition.h"
#include "utils/window_utils.h"
#include "window/small_windows.h"
#include "window/candidate_skin_palette.h"
#include "window/candidate_skin_scene.h"
#include "window/candidate_skin_tokens.h"
#include "window/candidate_wheel_paging.h"
#include "window/host_pointer_dispatch.h"
#include "window/ime_windows.h"
#include "window/ime_windows_internal.h"

#include "msimeui/Controls.h"
#include "msimeui/DeviceResources.h"
#include "msimeui/Layout.h"
#include "msimeui/Scene.h"
#include "msimeui/Theme.h"
#include "msimeui/Window.h"

#include "engine/common/helpcode_utils.h"
#include "engine/core/scheme_type.h"
#include "engine/core/word_item.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
D2D1_COLOR_F ColorFromRgb(UINT rgb, float alpha = 1.0f)
{
    return CandidateColorFromRgb(rgb, alpha);
}

D2D1_COLOR_F ParseCssColor(const std::string &text, D2D1_COLOR_F fallback)
{
    return ParseCandidateCssColor(text, fallback);
}

int AlignHostPixels(int value)
{
    constexpr int kBucket = 64;
    if (value < 1)
    {
        value = 1;
    }
    return ((value + kBucket - 1) / kBucket) * kBucket;
}

std::wstring AssetRoot()
{
    return CommonUtils::get_ime_data_path_w();
}

constexpr float kShadowPadLeft = 32.0f;
constexpr float kShadowPadTop = 20.0f;
constexpr float kShadowPadRight = 32.0f;
constexpr float kShadowPadBottom = 40.0f;

CandidateLayoutInputs ReadCandidateLayoutInputs(POINT caret, FLOAT scale, const std::string &layout)
{
    const HalfScreenDipLimits monitor = QueryHalfScreenDipLimitsForPoint(caret);
    CandidateLayoutInputs in;
    in.workAreaWidthPx = static_cast<double>(monitor.monitor.right) - static_cast<double>(monitor.monitor.left);
    in.workAreaHeightPx = static_cast<double>(monitor.monitor.bottom) - static_cast<double>(monitor.monitor.top);
    in.scale = scale > 0.0f ? scale : monitor.scale;
    in.horizontal = layout == "horizontal";
    in.singleLine = GetConfiguredCandidateWindowSingleLine();
    in.fixedWidth = in.horizontal && GetConfiguredCandidateWindowFixedWidth();
    in.fixedWidthRatio = GetConfiguredCandidateWindowFixedWidthRatio();
    in.fixedHeight = GetConfiguredCandidateWindowFixedHeight();
    in.fixedHeightRatio = GetConfiguredCandidateWindowFixedHeightRatio();
    in.framePadHorizontalDip = kShadowPadLeft + kShadowPadRight;
    in.framePadVerticalDip = kShadowPadTop + kShadowPadBottom;
    return in;
}

ResolvedCandidateScale PlacementScale(const ResolvedCandidateScale &resolved, POINT caret)
{
    if (resolved.scale > 0.0f)
    {
        return resolved;
    }
    const ResolvedCandidateScale now = ResolveCandidateScaleForCaret(caret);
    if (now.scale > 0.0f)
    {
        return now;
    }
    return {1.0f, CandidateScaleSource::Monitor};
}

// 候选窗 HWND 上的动图帧定时器。宿主自己的定时器编号见 ime_windows_internal.h（2–14），这里避开它们。
constexpr UINT_PTR kCandidateAnimationTimerId = 0x0A11;
constexpr UINT_PTR kCandidatePresentRetryTimerId = 0x0A12;

void LogPresentFailure(const FanyImeUi::CandidatePresentFailure &failure)
{
    // since_show_request_ms：离最近一次投出显示请求多久，用来区分「界面线程来不及画」和「画失败」。
    CAND_DIAG_LOGF(L"candidate-d2d present failed step={} hr={:#010x} since_show_request_ms={}", failure.step,
                   static_cast<std::uint32_t>(failure.error), GetTickCount64() - g_candidate_show_posted_tick.load());
}

} // namespace

struct CandidatePresenter::SkinSelection
{
    std::string skinId;
    std::string themeCand;
    bool light = false;
    // 窗口界面文字（右键菜单等）沿用中文主字体，与旧行为一致。
    std::string chineseFont;
    // 当前输入语言使用的字体，同时也是 fallbackFonts 的第一项。
    std::string languageFont;
    int fontSize = 0;
    int preeditFontSize = 0;
    std::string layout;
    std::string textColor;
    std::string firstTextColor;
    bool firstBackground = false;
    std::string preeditStyle;
    std::string englishFont;
    bool fitContent = false;
    bool translationFontActive = false;
    std::string translationFont;
    int translationFontSize = 0;
    int pageSize = 0;
    std::uint64_t reloadRevision = 0;
    bool systemTransparency = false;
    std::vector<std::string> fallbackFonts;
};

struct CandidatePresenter::FrameInput
{
    Global::CandidatePageSnapshotPtr page;
    FanyImeUi::CandidateFramePreedit preedit;
    POINT anchor{};
    SkinSelection skin;
    bool systemAnimations = false;
    CandidateLayoutInputs layout;
    ResolvedCandidateScale scale{};
};

CandidatePresenter::SkinSelection CandidatePresenter::ReadSkinSelection()
{
    SkinSelection skin;
    skin.skinId = GetConfiguredCandidateSkin();
    // Resolve the effective light/dark mode before the cache check: with
    // theme_cand = "follow" the raw setting is unchanged when theme_mode or
    // the Windows theme flips, but the resolved colors are what we render
    // with, so the resolved mode must participate in the fingerprint.
    skin.light = ResolveConfiguredTheme(GetConfiguredThemeCand()) == "light";
    skin.themeCand = GetConfiguredThemeCand();
    // 临时日文组字（中文模式下的日文输入）同样按日文渲染候选。
    const auto composition = Global::published_composition.Load();
    const bool japanese = composition->japanese_romaji || composition->japanese_kana ||
                          composition->temporary_japanese || GetActiveInputMode() == "japanese";
    skin.chineseFont = GetConfiguredCandidateFont();
    skin.fallbackFonts = GetConfiguredCandidateFontFallbacksForLanguage(japanese ? "japanese" : "chinese");
    skin.languageFont = skin.fallbackFonts.empty() ? std::string{} : skin.fallbackFonts.front();
    skin.fontSize = GetConfiguredCandidateFontSize();
    skin.preeditFontSize = GetConfiguredCandidateWindowPreeditFontSize();
    skin.layout = GetConfiguredCandidateWindowLayout();
    skin.textColor = GetConfiguredCandidateTextColor();
    skin.firstTextColor = GetConfiguredFirstCandidateTextColor();
    skin.firstBackground = GetConfiguredFirstCandidateBackground();
    skin.preeditStyle = GetConfiguredCandidateWindowPreeditStyle();
    skin.englishFont = GetConfiguredCandidateEnglishFont();
    skin.fitContent = GetConfiguredCandidateWindowFitContent();
    skin.translationFontActive =
        GetConfiguredCandidateTranslationsEnabled() || GetConfiguredEnglishCandidateTranslationsEnabled();
    skin.translationFont = GetConfiguredCandidateTranslationFont();
    skin.translationFontSize = GetConfiguredCandidateTranslationFontSize();
    skin.pageSize = GetConfiguredCandidatePageSize();
    skin.reloadRevision = GetCandidateSkinReloadRevision();
    skin.systemTransparency = SystemTransparencyEnabled();
    return skin;
}

CandidatePresenter::FrameInput CandidatePresenter::CollectFrameInput(POINT caret, SkinSelection skin)
{
    FrameInput input;
    input.anchor = caret;
    input.skin = std::move(skin);
    input.systemAnimations = SystemAnimationsEnabled();
    japanese::PreeditRange confirmed;
    std::wstring marked =
        typing::FormatPreedit(*Global::published_composition.Load(), ConfiguredPreeditSettings(), &confirmed);
    input.preedit = FanyImeUi::CollectFramePreedit(std::move(marked), confirmed, input.skin.preeditStyle == "empty");
    input.page = Global::LoadCandidatePageSnapshot();
    // Resolve the scale once per show and thread it through measure, clamping,
    // window sizing and rendering DPI — a foreground window changing mid-show
    // must not split measure (clamped at one scale) from placement (another).
    const ResolvedCandidateScale resolved = ResolveCandidateScaleForCaret(caret);
    input.layout = ReadCandidateLayoutInputs(caret, resolved.scale, input.skin.layout);
    input.scale = PlacementScale(resolved, caret);
    return input;
}

struct CandidatePresenter::PresentHost : FanyImeUi::CandidatePresentRecovery::Host
{
    explicit PresentHost(CandidatePresenter &presenter) : owner(presenter)
    {
    }
    bool shown() const override
    {
        return FanyNamedPipe::IsCandidateWindowOnScreen();
    }
    void withdraw() override
    {
        DrDictDock::Hide();
        owner.StopAnimationFrames();
        owner.CloakHost();
        FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::PaintFailed);
    }
    void schedule_retry(UINT delayMs) override
    {
        SetTimer(owner.hwnd_, kCandidatePresentRetryTimerId, delayMs, nullptr);
    }
    void cancel_retry() override
    {
        KillTimer(owner.hwnd_, kCandidatePresentRetryTimerId);
    }
    // 重试走正常的显示路径，画的是那时最新的页面和光标位置。
    void request_show() override
    {
        PostMessageW(owner.hwnd_, WM_SHOW_MAIN_WINDOW, 0, 0);
    }

    CandidatePresenter &owner;
};

struct CandidatePresenter::Impl
{
    explicit Impl(CandidatePresenter &presenter) : presentHost(presenter)
    {
    }

    PresentHost presentHost;
    FanyImeUi::CandidatePresentRecovery recovery{presentHost};
    msimeui::DeviceResources resources;
    std::unique_ptr<msimeui::Window> window;
    std::unique_ptr<FanyImeUi::CandidateClickThrough> clickThrough;
    msimeui::DeviceResources::AnimationClock::time_point animationEpoch{};
    msimeui::DeviceResources::AnimationClock::time_point frameTime{};
    // 整棵候选框场景与套皮肤的逻辑（与设置页的皮肤预览共用）。下面几个是它里面的控件，候选窗要直接摆弄；
    // 场景结构（排列方式、翻页箭头、卷轴展开）变了它们就换成新建的那一批（见 RebuildScene）。
    CandidateSkinScene scene;
    std::shared_ptr<msimeui::StackPanel> root;
    std::shared_ptr<msimeui::Card> card;
    std::shared_ptr<msimeui::TextBlock> preedit;
    std::shared_ptr<msimeui::CandidateList> list;
    // 皮肤关掉翻页箭头时为空。
    std::shared_ptr<msimeui::PagerArrows> pager;
    // 卷轴展开皮肤（横排）才有这几样，其余皮肤为空。开了展开就不放翻页箭头。
    std::shared_ptr<CandidateExpandToggle> expandToggle;
    std::shared_ptr<msimeui::CandidateList> expandGrid;
    std::shared_ptr<CandidateExpandContent> expandContent;
    std::shared_ptr<msimeui::ScrollViewer> expandScroller;
    std::shared_ptr<CandidateExpandBody> expandBody;
    std::shared_ptr<msimeui::Popup> contextMenu;
    std::shared_ptr<msimeui::Popup> contextSubmenu;
    std::shared_ptr<msimeui::MenuFlyoutItem> fixPositionItem;
    D2D1_COLOR_F menuFill = D2D1::ColorF(0x2D2D2D);
    D2D1_COLOR_F menuBorder = ParseCssColor("#9b9b9b2e", D2D1::ColorF(0x3A3A3A, 0.18f));
    D2D1_COLOR_F menuText = D2D1::ColorF(0xE9E8E8);
    D2D1_COLOR_F menuHover = D2D1::ColorF(0x414141);
    RECT hostRectBeforeMenu{};
    POINT menuClient{};
    // ExpandHostForMenu 给场景设的根偏移（DIP）。菜单开着时布局尺寸要把它算进去。
    msimeui::PointF menuContentOffsetDip{};
    float contextSubmenuWidthDip = 0.0f;
    bool contextMenuOpen = false;
    bool contextSubmenuOpen = false;
    bool contextSubmenuLeft = false;
    bool contextSubmenuAbove = false;
    bool hostExpandedForMenu = false;
    size_t contextMenuPageIndex = 0;
};

CandidatePresenter::CandidatePresenter() = default;

CandidatePresenter &CandidatePresenter::Instance()
{
    static CandidatePresenter instance;
    return instance;
}

bool CandidatePresenter::IsBound() const
{
    return bound_;
}

bool CandidatePresenter::Bind(HWND hwnd)
{
    hwnd_ = hwnd;
    if (!hwnd)
    {
        bound_ = false;
        impl_.reset();
        return false;
    }
    impl_ = std::make_unique<Impl>(*this);
    // 场景里的点击都投递回候选窗的窗口过程，由宿主转给工作线程，不在鼠标分发途中改动状态。
    CandidateSkinScene::Callbacks callbacks;
    callbacks.itemActivated = [this](size_t index) { CommitItem(index); };
    callbacks.itemContextMenu = [this](size_t index, const POINT &clientPoint) {
        ShowItemContextMenu(index, clientPoint);
    };
    callbacks.pageArrow = [this](bool next) {
        if (hwnd_)
        {
            PostMessageW(hwnd_, WM_PAGE_CANDIDATE_ARROW, next ? CANDIDATE_PAGE_NEXT : CANDIDATE_PAGE_PREVIOUS, 1);
        }
    };
    callbacks.expandToggle = [this]() {
        if (hwnd_)
        {
            PostMessageW(hwnd_, WM_TOGGLE_CANDIDATE_EXPAND, 0, 0);
        }
    };
    callbacks.gridItemActivated = [this](size_t index) { CommitExpandedItem(index); };
    impl_->scene = CandidateSkinScene(std::move(callbacks));
    impl_->window = std::make_unique<msimeui::Window>(L"metasequoiaime_windows", L"cand", 1, 1);
    impl_->window->AdoptExistingHwnd(hwnd);
    impl_->window->SetStealFocusOnClick(false);
    impl_->clickThrough =
        std::make_unique<FanyImeUi::CandidateClickThrough>(hwnd, [this](msimeui::DeviceResources &resources) {
            resources.SetAnimationsEnabled(impl_->resources.AreAnimationsEnabled());
            resources.SetAnimationEpoch(impl_->animationEpoch);
            resources.SetFrameTime(impl_->frameTime);
            impl_->scene.PaintOutsideCard(resources);
        });
    bound_ = true;
    // 绘制设备此刻建不起来（开机时磁盘或显卡正忙）不算绑定失败：每一帧都会先确保设备，之后的显示请求能建起来。
    const bool composition = impl_->resources.EnsureForComposition(hwnd);
    if (!composition)
    {
        LogPresentFailure({L"bind", impl_->resources.LastError()});
        impl_->resources.DiscardTarget();
    }
    // 先按当前皮肤搭好场景，第一次显示之前窗口就有内容可画。
    ApplySkin(ReadSkinSelection());
    CAND_DIAG_LOGF(L"candidate-d2d bind hwnd={:#x} composition={}", reinterpret_cast<uintptr_t>(hwnd),
                   composition ? 1 : 0);
    return bound_;
}

void CandidatePresenter::RebuildScene()
{
    if (!impl_ || !impl_->window || !impl_->scene.Root())
    {
        return;
    }
    // 场景由 CandidateSkinScene 搭（设置页的皮肤预览用的是同一份），这里只留下候选窗要直接摆弄的控件。
    impl_->root = impl_->scene.Root();
    impl_->card = impl_->scene.CardVisual();
    impl_->preedit = impl_->scene.Preedit();
    impl_->list = impl_->scene.List();
    impl_->pager = impl_->scene.Pager();
    impl_->expandToggle = impl_->scene.ExpandToggle();
    impl_->expandGrid = impl_->scene.ExpandGrid();
    impl_->expandContent = impl_->scene.ExpandContent();
    impl_->expandScroller = impl_->scene.ExpandScroller();
    impl_->expandBody = impl_->scene.ExpandBody();
    auto scene = std::make_unique<msimeui::Scene>();
    scene->SetRoot(impl_->root);
    impl_->window->SetScene(std::move(scene));
}

void CandidatePresenter::ApplySkin(const SkinSelection &skin)
{
    if (!impl_ || !impl_->window)
    {
        return;
    }
    std::ostringstream fingerprint;
    fingerprint << skin.skinId << '|' << skin.themeCand << '|' << (skin.light ? 'L' : 'D') << '|' << skin.chineseFont
                << '|' << skin.languageFont << '|' << skin.fontSize << '|' << skin.preeditFontSize << '|' << skin.layout
                << '|' << skin.textColor << '|' << skin.firstTextColor << '|' << skin.firstBackground << '|'
                << skin.preeditStyle;
    fingerprint << '|' << skin.englishFont << '|' << skin.fitContent;
    // 译文字体只在候选词翻译开着时生效，开关本身也要进指纹。
    fingerprint << '|' << skin.translationFontActive << '|' << skin.translationFont.size() << ':'
                << skin.translationFont << '|' << skin.translationFontSize;
    // 卷轴展开网格的列数上限跟每页候选数走。
    fingerprint << '|' << skin.pageSize;
    // 同一个外部皮肤的 skin.toml 或图片改了，只有强制重载能看出来；带上重载代数让 D2D 也重读 manifest。
    fingerprint << '|' << skin.reloadRevision;
    // 亚克力皮肤在透明效果开关切换后要换底色和合成方式。
    fingerprint << '|' << (skin.systemTransparency ? 'T' : 't') << (backdropUnavailable_ ? 'U' : 'u');
    for (const auto &font : skin.fallbackFonts)
        fingerprint << '|' << font.size() << ':' << font;
    const std::string skinKey = fingerprint.str();
    if (skinKey == lastSkinFingerprint_ && impl_->card)
    {
        return;
    }
    lastSkinFingerprint_ = skinKey;
    // 换了皮肤：旧皮肤的动图不再续帧，新皮肤的动画从这一次显示重新起算。强制重载（重载代数变了）
    // 也走到这里，丢掉已解码的图片，皮肤目录里换过的图才会重新读取。
    StopAnimationFrames();
    animationClockRunning_ = false;
    impl_->resources.ClearImageCaches();
    impl_->clickThrough->Reset();

    CandidateSkinScene::Settings settings;
    settings.skinsRoot = std::filesystem::path(AssetRoot()) / L"skins";
    settings.skinId = skin.skinId;
    settings.light = skin.light;
    settings.horizontal = skin.layout == "horizontal";
    settings.fontSize = static_cast<float>((std::max)(12, skin.fontSize));
    settings.preeditFontSize = static_cast<float>((std::max)(12, skin.preeditFontSize));
    settings.fontFamily = string_to_wstring(ResolveSystemFontFamilyForCss(skin.englishFont));
    settings.languageFontFamily = string_to_wstring(ResolveSystemFontFamilyForCss(skin.languageFont));
    settings.resolveFontFamily = [](const std::string &family) {
        return string_to_wstring(ResolveSystemFontFamilyForCss(family));
    };
    for (const auto &font : skin.fallbackFonts)
        settings.fallbackFontFamilies.push_back(string_to_wstring(ResolveSystemFontFamilyForCss(font)));
    if (skin.translationFontActive)
    {
        if (!skin.translationFont.empty())
            settings.translationFontFamily = string_to_wstring(ResolveSystemFontFamilyForCss(skin.translationFont));
        settings.translationFontSize = static_cast<float>(skin.translationFontSize);
    }
    settings.textColor = skin.textColor;
    settings.firstTextColor = skin.firstTextColor;
    settings.firstBackground = skin.firstBackground;
    settings.preeditHidden = skin.preeditStyle == "empty";
    settings.fitContent = skin.fitContent;
    settings.pageSize = skin.pageSize;
    settings.framePadding = {kShadowPadLeft, kShadowPadTop, kShadowPadRight, kShadowPadBottom};
    settings.backdropAvailable = !backdropUnavailable_ && skin.systemTransparency;
    const CandidateSkinScene::Result result = impl_->scene.Apply(settings);
    if (result.rebuilt)
    {
        // 旧场景的展开面板随场景一起丢掉，界面与工作线程都回到收起状态。
        SetExpanded(false);
        RebuildScene();
        lastSkinFingerprint_ = skinKey;
    }
    const CandSkinTokens &tokens = result.tokens;
    expandRows_ = result.expandRows;
    expandRowStepDip_ = result.expandRowStepDip;
    fitContent_ = result.fitContent;
    cardMinWidthDip_ = result.cardMinWidthDip;
    skinAnimates_ = result.skinAnimates;
    backdropActive_ = result.backdropActive;
    backdropRadiusDip_ = tokens.radius;
    if (backdropActive_)
    {
        impl_->resources.SetBackdropMaterial(result.backdropMaterial);
    }
    impl_->resources.SetBackdropComposition(backdropActive_);
    impl_->menuFill = tokens.menuFill;
    impl_->menuBorder = tokens.menuBorder;
    impl_->menuText = tokens.menuText;
    impl_->menuHover = tokens.menuHover;

    msimeui::Theme theme = msimeui::ThemeManager::GetCurrent();
    theme.textInputFontFamily = string_to_wstring(ResolveSystemFontFamilyForCss(skin.chineseFont));
    if (theme.textInputFontFamily.empty())
    {
        theme.textInputFontFamily = L"Microsoft YaHei UI";
    }
    theme.uiFontFamily = theme.textInputFontFamily;
    theme.surface = tokens.surface;
    theme.border = tokens.border;
    theme.textPrimary = result.palette.text;
    theme.textSecondary = tokens.number;
    theme.primary = tokens.accent;
    theme.windowBackground = D2D1::ColorF(0, 0.0f);
    msimeui::ThemeManager::SetCurrent(theme);
}

void CandidatePresenter::FillItemsFromUi(const Global::CandidatePageSnapshotPtr &page)
{
    paintedPage_ = page;
    drDictDockWord_ = page->dr_dict_dock_word;
    std::vector<msimeui::CandidateList::Item> items;
    items.reserve(page->page_views.size());
    std::vector<CandidateSkinScene::PageWord> words;
    words.reserve(page->page_views.size());
    for (size_t i = 0; i < page->page_views.size(); ++i)
    {
        const auto &view = page->page_views[i];
        words.push_back({string_to_wstring(view.text), string_to_wstring(view.badge)});
        msimeui::CandidateList::Item item;
        item.label =
            page->letter_labels && i < 26 ? std::wstring(1, static_cast<wchar_t>(L'a' + i)) : std::to_wstring(i + 1);
        item.text = words.back().text + words.back().badge;
        item.pinned = view.fixed_position;
        item.annotation = string_to_wstring(view.annotation);
        // 译文开关关着时工作线程不给候选填译文（见 PrepareCandidateTranslationRequest），这里有就画；
        // 音标（英文候选的不受译文开关管）画在译文前面，用词性那种次要色。
        if (!view.phonetic.empty())
        {
            const std::wstring phonetic = L"/" + string_to_wstring(view.phonetic) + L"/";
            item.translationRuns.push_back(
                {0, static_cast<UINT32>(phonetic.size()), msimeui::CandidateList::TextRunRole::Secondary});
            item.translation = phonetic;
            if (!view.translation.empty())
                item.translation += L"  ";
        }
        if (!view.translation.empty())
        {
            // 逐段转成 UTF-16 再拼起来，区间按拼出来的串计。
            for (const auto &segment : FanyImeIpc::SegmentTranslationGloss(view.translation))
            {
                const std::wstring text = string_to_wstring(segment.text);
                if (segment.kind != FanyImeIpc::TranslationSegmentKind::Text)
                {
                    item.translationRuns.push_back({static_cast<UINT32>(item.translation.size()),
                                                    static_cast<UINT32>(text.size()),
                                                    segment.kind == FanyImeIpc::TranslationSegmentKind::Separator
                                                        ? msimeui::CandidateList::TextRunRole::Delimiter
                                                        : msimeui::CandidateList::TextRunRole::Secondary});
                }
                item.translation += text;
            }
        }
        items.push_back(std::move(item));
    }
    ignoreSelectionCallback_ = true;
    impl_->list->SetItems(std::move(items));
    impl_->list->SetSelectedIndex(static_cast<size_t>((std::max)(0, page->selected_index_in_page)));
    ignoreSelectionCallback_ = false;
    impl_->scene.SetDecorationCandidates(words, static_cast<size_t>((std::max)(0, page->selected_index_in_page)));
    if (impl_->pager)
    {
        impl_->pager->SetEnabled(page->has_previous_page, page->has_next_page);
    }
    if (impl_->expandBody)
    {
        std::vector<msimeui::CandidateList::Item> gridItems;
        if (expanded_)
        {
            // 换了一批后续候选（新的一页或别的输入）就回到顶部；只是往后追加了候选则保持滚动位置。
            const bool sameContent = page->expanded_start == expandedStart_ && !expandedWords_.empty() &&
                                     !page->expanded_words.empty() &&
                                     page->expanded_words.front() == expandedWords_.front();
            if (!sameContent)
            {
                impl_->expandScroller->SetScrollOffset(0.0f);
                // 新的一批还没请求过「再展开」。
                expandRequestedCount_ = static_cast<size_t>(-1);
            }
            expandedStart_ = page->expanded_start;
            expandedWords_ = page->expanded_words;
            gridItems.reserve(expandedWords_.size());
            for (const auto &word : expandedWords_)
            {
                msimeui::CandidateList::Item item;
                item.text = word;
                gridItems.push_back(std::move(item));
            }
        }
        const bool showGrid = !gridItems.empty();
        impl_->expandGrid->SetItems(std::move(gridItems));
        impl_->expandContent->SetShowGrid(showGrid);
        impl_->expandToggle->SetExpanded(expanded_);
    }
}

void CandidatePresenter::CommitItem(size_t pageIndex)
{
    if (!hwnd_)
    {
        return;
    }
    PostMessageW(hwnd_, WM_COMMIT_CANDIDATE, static_cast<WPARAM>(pageIndex + 1), 0);
}

void CandidatePresenter::CommitExpandedItem(size_t gridIndex)
{
    if (!hwnd_ || gridIndex >= expandedWords_.size())
    {
        return;
    }
    // 文字随消息交给宿主窗口过程，由它释放。
    auto *text = new (std::nothrow) std::wstring(expandedWords_[gridIndex]);
    if (text && !PostMessageW(hwnd_, WM_COMMIT_CANDIDATE_AT,
                              static_cast<WPARAM>(static_cast<size_t>(expandedStart_) + gridIndex),
                              reinterpret_cast<LPARAM>(text)))
    {
        delete text;
    }
}

void CandidatePresenter::SetExpanded(bool expanded)
{
    expanded_ = expanded;
    Global::candidate_expand_panel_open.store(expanded, std::memory_order_release);
    if (!expanded)
    {
        expandedWords_.clear();
        expandedStart_ = 0;
        expandRequestedCount_ = 0;
    }
    if (!impl_ || !impl_->expandBody)
    {
        return;
    }
    impl_->expandToggle->SetExpanded(expanded);
    if (!expanded)
    {
        impl_->expandGrid->SetItems({});
        impl_->expandContent->SetShowGrid(false);
        impl_->expandScroller->SetScrollOffset(0.0f);
    }
}

bool CandidatePresenter::ToggleExpanded()
{
    if (!bound_ || !impl_ || !impl_->window || !impl_->expandBody || !FanyNamedPipe::IsCandidateWindowOnScreen())
    {
        return false;
    }
    if (expanded_)
    {
        SetExpanded(false);
    }
    else
    {
        SetExpanded(true);
        // 后续候选由工作线程展开一批后随候选页一起发布过来，再刷新一次界面。
        expandRequestedCount_ = static_cast<size_t>(-1);
        PostMessageW(hwnd_, WM_EXPAND_CANDIDATES, 0, 0);
    }
    return true;
}

void CandidatePresenter::RequestMoreExpandedIfNearEnd()
{
    if (!expanded_ || !impl_ || !impl_->expandScroller || !hwnd_)
    {
        return;
    }
    // 滚到最后一行附近、且这一批候选还没请求过时，再要一批；工作线程展开不出新的就不会变，也就不再请求。
    const float remaining = impl_->expandScroller->GetMaxScrollOffset() - impl_->expandScroller->GetScrollOffset();
    if (remaining > expandRowStepDip_ * 1.5f || expandedWords_.size() == expandRequestedCount_)
    {
        return;
    }
    expandRequestedCount_ = expandedWords_.size();
    PostMessageW(hwnd_, WM_EXPAND_CANDIDATES, 0, 0);
}

void CandidatePresenter::ScrollExpanded(short delta)
{
    if (!expanded_ || !impl_ || !impl_->expandScroller)
    {
        return;
    }
    // 首行与网格一起滚，一格滚一行；高精度滚轮按比例滚。滚到顶或底就停住，展开与收起只认按钮。
    const float offset = impl_->expandScroller->GetScrollOffset();
    impl_->expandScroller->SetScrollOffset(offset - static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) *
                                                        expandRowStepDip_);
    RequestMoreExpandedIfNearEnd();
    impl_->clickThrough->Change();
    Present();
    ValidateRect(hwnd_, nullptr);
}

namespace
{
constexpr float kContextMenuWidthDip = 108.0f;
constexpr float kContextSubmenuWidthDip = 96.0f;

void StyleContextPopup(msimeui::Popup &popup, const D2D1_COLOR_F &fill, const D2D1_COLOR_F &border, float width)
{
    popup.SetMatchAnchorWidth(false);
    popup.SetWidth(width);
    popup.SetPadding({2.0f, 2.0f, 2.0f, 2.0f});
    popup.SetBackgroundFill(fill);
    popup.SetBorderColor(border);
    popup.SetCornerRadius(6.0f);
    popup.SetShadowEnabled(true);
    popup.SetOffset(0.0f, 0.0f);
    popup.SetConstrainToViewport(true);
}
} // namespace

void CandidatePresenter::ShowItemContextMenu(size_t pageIndex, POINT clientPoint)
{
    if (!hwnd_ || !impl_ || !impl_->list || !impl_->window)
    {
        return;
    }

    // Resolve the click on screen first: when a menu is already open the host is
    // grown (possibly left/up), and CloseContextMenu below moves it back, so the
    // client point would no longer map to where the cursor is.
    POINT clickScreen = clientPoint;
    ClientToScreen(hwnd_, &clickScreen);
    CloseContextMenu(true);
    impl_->clickThrough->Change();
    impl_->contextMenuPageIndex = pageIndex;

    // A mouse callback has no posted-message handoff at all, so it must not walk the worker's live page either.
    // 菜单的词和随动作发回的代次都取屏上那一页：已发布但还没画出来的一页不算。
    const Global::CandidatePageSnapshotPtr page = paintedPage_;
    const std::uint64_t paintedGeneration = FanyNamedPipe::LastPaintedCandidatePageGeneration();
    if (!page)
    {
        return;
    }
    FanyNamedPipe::NoteCandidateUiInteraction(paintedGeneration);
    std::wstring word;
    if (pageIndex < page->page_words.size())
    {
        word = page->page_words[pageIndex];
    }
    size_t codePoints = 0;
    for (size_t i = 0; i < word.size(); ++i)
    {
        ++codePoints;
        if (i + 1 < word.size() && IS_HIGH_SURROGATE(word[i]) && IS_LOW_SURROGATE(word[i + 1]))
        {
            ++i;
        }
    }
    const bool showDelete = codePoints != 1;
    const WPARAM oneBased = static_cast<WPARAM>(pageIndex + 1);
    const LPARAM painted = static_cast<LPARAM>(paintedGeneration);

    auto makeItem = [this](const std::wstring &text, bool hasSubmenu, std::function<void()> onClick) {
        auto item = std::make_shared<msimeui::MenuFlyoutItem>(text, hasSubmenu);
        item->SetColors(impl_->menuText, impl_->menuHover);
        if (onClick)
        {
            item->SetOnClick(std::move(onClick));
        }
        return item;
    };

    auto stack = std::make_shared<msimeui::StackPanel>(0.0f);
    auto pin = makeItem(L"置顶", false, [this, oneBased, painted]() {
        CloseContextMenu(true);
        PostMessageW(hwnd_, WM_PIN_TO_TOP_CANDIDATE, oneBased, painted);
    });
    pin->SetOnHover([this](bool hovered) {
        if (hovered)
        {
            CloseFixSubmenu();
        }
    });
    impl_->fixPositionItem = makeItem(L"固定排位", true, {});
    impl_->fixPositionItem->SetOnHover([this](bool hovered) {
        if (hovered)
        {
            OpenFixSubmenu();
        }
    });
    stack->AddChild(pin);
    stack->AddChild(impl_->fixPositionItem);
    if (showDelete)
    {
        auto del = makeItem(L"删除", false, [this, oneBased, painted]() {
            CloseContextMenu(true);
            PostMessageW(hwnd_, WM_DELETE_CANDIDATE, oneBased, painted);
        });
        del->SetOnHover([this](bool hovered) {
            if (hovered)
            {
                CloseFixSubmenu();
            }
        });
        stack->AddChild(del);
    }
    // DR Dict 词典联动：查的是右键时看见的这个候选。点击点就是鼠标位置，弹窗开在它旁边。
    if (GetConfiguredDrDictEnabled() && !word.empty())
    {
        auto lookup = makeItem(L"查词典", false, [this, word]() {
            POINT at{};
            GetCursorPos(&at);
            // 关菜单会销毁这一项连同这个 lambda，先把要用的值拷出来。
            std::wstring target = word;
            CloseContextMenu(true);
            DrDictLookup::LookupAtPointer(std::move(target), at);
        });
        lookup->SetOnHover([this](bool hovered) {
            if (hovered)
            {
                CloseFixSubmenu();
            }
        });
        stack->AddChild(lookup);
    }

    auto subStack = std::make_shared<msimeui::StackPanel>(0.0f);
    for (int position = 1; position <= 5; ++position)
    {
        const std::wstring label = L"第 " + std::to_wstring(position) + L" 位";
        subStack->AddChild(makeItem(label, false, [this, oneBased, position, painted]() {
            CloseContextMenu(true);
            PostMessageW(hwnd_, WM_FIX_CANDIDATE_POSITION, MAKEWPARAM(oneBased, position), painted);
        }));
    }
    auto separator = std::make_shared<msimeui::MenuSeparator>();
    separator->SetColor(D2D1::ColorF(impl_->menuText.r, impl_->menuText.g, impl_->menuText.b, 0.125f));
    subStack->AddChild(separator);
    subStack->AddChild(makeItem(L"取消固定", false, [this, oneBased, painted]() {
        CloseContextMenu(true);
        PostMessageW(hwnd_, WM_CLEAR_CANDIDATE_POSITION, oneBased, painted);
    }));

    impl_->contextMenu = std::make_shared<msimeui::Popup>(stack);
    StyleContextPopup(*impl_->contextMenu, impl_->menuFill, impl_->menuBorder, kContextMenuWidthDip);
    impl_->contextSubmenu = std::make_shared<msimeui::Popup>(subStack);
    StyleContextPopup(*impl_->contextSubmenu, impl_->menuFill, impl_->menuBorder, kContextSubmenuWidthDip);

    // Measure before placing: the menu height depends on how many items the
    // candidate allows (a single-character word has no delete item). Lay the
    // menu out once at the origin so the plan reads the real bounds of the item
    // the submenu hangs off instead of assuming a padding and a row height.
    const msimeui::SizeF menuSize = impl_->contextMenu->MeasureInLayout({kContextMenuWidthDip, 4096.0f});
    impl_->contextMenu->ArrangeInLayout({0.0f, 0.0f, menuSize.width, menuSize.height});
    const msimeui::RectF item = impl_->fixPositionItem->GetBounds();
    const msimeui::SizeF submenuSize = impl_->contextSubmenu->MeasureInLayout({kContextSubmenuWidthDip, 4096.0f});
    impl_->contextSubmenuWidthDip = submenuSize.width;

    FanyImeUi::CandidateMenuMetrics metrics{};
    metrics.menuWidthDip = menuSize.width;
    metrics.menuHeightDip = menuSize.height;
    metrics.submenuWidthDip = submenuSize.width;
    metrics.submenuHeightDip = submenuSize.height;
    metrics.submenuItemLeftDip = item.x;
    metrics.submenuItemTopDip = item.y;
    metrics.submenuItemWidthDip = item.width;
    metrics.submenuItemHeightDip = item.height;
    ExpandHostForMenu(clickScreen, metrics);

    // The plan already placed the menu inside the grown host, so it opens from
    // its planned top-left corner and the popup has nothing left to clamp.
    const msimeui::PointF origin = impl_->window->ClientPixelsToDips(impl_->menuClient);
    impl_->contextMenu->SetAnchorRect({origin.x, origin.y, 1.0f, 0.0f});
    impl_->contextMenu->SetPlacement(msimeui::PopupPlacement::BelowLeading);

    if (msimeui::Scene *scene = impl_->window->GetScene())
    {
        scene->AddPopup(impl_->contextMenu, [this]() { CloseContextMenu(true); });
        impl_->contextMenuOpen = true;
    }
    Present();
    // The resize above was done without presenting; this frame is current.
    ValidateRect(hwnd_, nullptr);
}

void CandidatePresenter::CloseContextMenu(bool restoreHost)
{
    if (!impl_ || !impl_->window)
    {
        return;
    }

    // ShowFromGlobalState and Hide call this on every keystroke, so the hover
    // teardown and the repaint below only run when a menu is actually up.
    const bool hadPopup = impl_->contextMenu || impl_->contextSubmenu;
    if (hadPopup)
    {
        impl_->clickThrough->Change();
        // Window caches the hovered and focused Visual as raw pointers. They
        // point into the popup destroyed a few lines below, so they have to be
        // dropped first or the next mouse message dispatches through a dangling
        // pointer.
        impl_->window->DispatchImportedMessage(WM_MOUSELEAVE, 0, 0);
        impl_->window->FocusVisual(nullptr);
    }

    if (msimeui::Scene *scene = impl_->window->GetScene())
    {
        if (impl_->contextSubmenu)
        {
            scene->RemovePopup(impl_->contextSubmenu.get(), false);
        }
        if (impl_->contextMenu)
        {
            scene->RemovePopup(impl_->contextMenu.get(), false);
        }
    }
    impl_->contextMenuOpen = false;
    impl_->contextSubmenuOpen = false;
    impl_->fixPositionItem.reset();
    impl_->contextMenu.reset();
    impl_->contextSubmenu.reset();
    // Move the host back before dropping the content offset, and present only
    // once both are in place: a frame drawn with the offset cleared but the host
    // still grown left/up (or the reverse) shows the card shifted.
    const bool hostMoved = restoreHost && RestoreHostAfterMenu();
    if (!restoreHost)
    {
        impl_->hostExpandedForMenu = false;
    }
    impl_->menuContentOffsetDip = {};
    if (msimeui::Scene *scene = impl_->window->GetScene())
    {
        scene->SetRootOffset({0.0f, 0.0f});
    }
    if (hadPopup || hostMoved)
    {
        Present();
        ValidateRect(hwnd_, nullptr);
    }
}

void CandidatePresenter::OpenFixSubmenu()
{
    if (!impl_ || !impl_->window || !impl_->contextSubmenu || !impl_->fixPositionItem || impl_->contextSubmenuOpen)
    {
        return;
    }
    const msimeui::RectF anchor = impl_->fixPositionItem->GetBounds();
    if (anchor.width < 1.0f || anchor.height < 1.0f)
    {
        return;
    }
    impl_->contextSubmenu->SetAnchorRect(anchor);
    // AboveLeading still ends level with the item: the offset carries its
    // height, so only the placement side has to change.
    impl_->contextSubmenu->SetPlacement(impl_->contextSubmenuAbove ? msimeui::PopupPlacement::AboveLeading
                                                                   : msimeui::PopupPlacement::BelowLeading);
    // Same overlap and measured width the placement plan reserved room for.
    constexpr float overlap = FanyImeUi::kCandidateSubmenuOverlapDip;
    const float submenuWidth =
        impl_->contextSubmenuWidthDip > 0.0f ? impl_->contextSubmenuWidthDip : kContextSubmenuWidthDip;
    impl_->contextSubmenu->SetOffset(impl_->contextSubmenuLeft ? overlap - submenuWidth : anchor.width - overlap,
                                     -anchor.height);
    if (msimeui::Scene *scene = impl_->window->GetScene())
    {
        scene->AddPopup(impl_->contextSubmenu, [this]() { impl_->contextSubmenuOpen = false; });
        impl_->contextSubmenuOpen = true;
    }
}

void CandidatePresenter::CloseFixSubmenu()
{
    if (!impl_ || !impl_->window || !impl_->contextSubmenu || !impl_->contextSubmenuOpen)
    {
        return;
    }
    // The submenu visual outlives this call (contextSubmenu keeps it alive for
    // a later reopen), but it leaves the scene here, so the cached hover has to
    // go with it. Focus stays where it is: the parent menu is still open.
    impl_->window->DispatchImportedMessage(WM_MOUSELEAVE, 0, 0);
    if (msimeui::Scene *scene = impl_->window->GetScene())
    {
        scene->RemovePopup(impl_->contextSubmenu.get(), false);
    }
    impl_->contextSubmenuOpen = false;
    Present();
}

void CandidatePresenter::ExpandHostForMenu(POINT clickScreen, const FanyImeUi::CandidateMenuMetrics &metrics)
{
    if (!hwnd_ || !impl_ || !impl_->window)
    {
        return;
    }
    RECT windowRect{};
    GetWindowRect(hwnd_, &windowRect);
    if (!impl_->hostExpandedForMenu)
    {
        impl_->hostRectBeforeMenu = windowRect;
        impl_->hostExpandedForMenu = true;
    }

    const float dpi = impl_->window->GetDpi();
    const FanyImeUi::CandidateMenuPlacement plan = FanyImeUi::PlanCandidateMenuPlacement(
        windowRect, clickScreen, GetMonitorCoordinatesFromPoint(clickScreen), dpi / 96.0f, metrics);

    impl_->contextSubmenuLeft = plan.submenuLeft;
    impl_->contextSubmenuAbove = plan.submenuAbove;
    impl_->menuClient = plan.menuClient;

    // Growing left/up would drag the card with the window; shift the scene back
    // by the same amount so only the popup gets the extra room. The offset is
    // set before the move and the WM_SIZE of the move does not present (same
    // guard as PlaceAndShow), so no frame pairs the moved origin with an
    // unshifted card. The caller presents once everything is in place.
    impl_->menuContentOffsetDip = {plan.contentOffsetXDip, plan.contentOffsetYDip};
    if (msimeui::Scene *scene = impl_->window->GetScene())
    {
        scene->SetRootOffset(impl_->menuContentOffsetDip);
    }
    const bool resized = plan.host.left != windowRect.left || plan.host.top != windowRect.top ||
                         plan.host.right != windowRect.right || plan.host.bottom != windowRect.bottom;
    if (resized)
    {
        placingHost_ = true;
        SetWindowPos(hwnd_, HWND_TOPMOST, plan.host.left, plan.host.top, plan.host.right - plan.host.left,
                     plan.host.bottom - plan.host.top, SWP_NOACTIVATE | SWP_NOZORDER);
        placingHost_ = false;
    }
}

bool CandidatePresenter::RestoreHostAfterMenu()
{
    if (!hwnd_ || !impl_ || !impl_->hostExpandedForMenu)
    {
        return false;
    }
    const RECT &rc = impl_->hostRectBeforeMenu;
    // The caller clears the content offset and presents right after; a present
    // from this WM_SIZE would draw the still-offset card at the restored origin.
    placingHost_ = true;
    SetWindowPos(hwnd_, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOACTIVATE | SWP_NOZORDER);
    placingHost_ = false;
    impl_->hostExpandedForMenu = false;
    return true;
}

bool CandidatePresenter::PlaceAndShow(POINT caret, float widthDip, float heightDip, float cardLeftDip, float cardTopDip,
                                      const ResolvedCandidateScale &resolved, const CandidateLayoutLimits &layoutLimits,
                                      bool verticalLayout)
{
    const FLOAT scale = resolved.scale;
    const CandidateScaleSource scaleSource = resolved.source;
    // 和量版式时同一份上限（固定宽度 / 固定高度会把它放开到半屏以外）。Present 会按这里记下的尺寸
    // 重新排版，若在这里另按半屏截，绘制时卡片会比截断候选时小，最后几行就画到卡片外面。
    widthDip = (std::min)(widthDip, layoutLimits.maxWidthDip);
    heightDip = (std::min)(heightDip, layoutLimits.maxHeightDip);
    lastLayoutWidthDip_ = widthDip;
    lastLayoutHeightDip_ = heightDip;
    cardLeftDip = (std::max)(0.0f, cardLeftDip);
    cardTopDip = (std::max)(0.0f, (std::min)(cardTopDip, heightDip));
    float cardWidthDip = (std::max)(widthDip - cardLeftDip - kShadowPadRight, 1.0f);
    float cardHeightDip = (std::max)(heightDip - cardTopDip - kShadowPadBottom, 1.0f);
    if (impl_->card)
    {
        const msimeui::RectF card = impl_->card->GetBounds();
        if (card.width > 1.0f)
        {
            cardWidthDip = card.width;
        }
        if (card.height > 1.0f)
        {
            cardHeightDip = card.height;
        }
    }
    auto properPos = std::make_shared<std::pair<int, int>>();
    // Position the opaque card, not the decoration or drop shadow around it.
    AdjustCandidateWindowPosition(&caret, {cardWidthDip, cardHeightDip}, properPos, verticalLayout, scale,
                                  cardWidthDip);
    int widthPx = AlignHostPixels((std::max)(1, static_cast<int>(std::ceil(widthDip * scale))));
    int heightPx = AlignHostPixels((std::max)(1, static_cast<int>(std::ceil(heightDip * scale))));
    widthPx = (std::max)(widthPx, lastHostWidthPx_);
    heightPx = (std::max)(heightPx, lastHostHeightPx_);
    lastHostWidthPx_ = widthPx;
    lastHostHeightPx_ = heightPx;
    const int cardLeftPx = static_cast<int>(std::lround(cardLeftDip * scale));
    const int cardTopPx = static_cast<int>(std::lround(cardTopDip * scale));
    const int cardHeightPx = static_cast<int>(std::lround(cardHeightDip * scale));
    int x = properPos->first - cardLeftPx;
    int y = properPos->second - cardTopPx;
    const MonitorCoordinates monitor = GetMonitorCoordinatesFromPoint(caret);
    // Clamp the opaque card, not the host window — same rule the vertical branch
    // below already follows. The host carries transparent shadow padding, is
    // rounded up to a 64px bucket and only ever grows while typing, so clamping
    // *its* right edge shoved the card left by all of that slack. AdjustCandidate-
    // WindowPosition had already parked the card flush against the screen edge;
    // deleting a character kept the stale (larger) host width, so the card's left
    // edge froze and its right edge drifted further from the edge on every delete.
    const int cardWidthPx = (std::max)(1, static_cast<int>(std::ceil(cardWidthDip * scale)));
    if (x + cardLeftPx + cardWidthPx > monitor.right)
    {
        x = monitor.right - cardLeftPx - cardWidthPx - 2;
    }
    if (x + cardLeftPx < monitor.left)
    {
        x = monitor.left + 2 - cardLeftPx;
    }
    const int cardBottom = y + cardTopPx + cardHeightPx;
    if (cardBottom > monitor.bottom)
    {
        y = monitor.bottom - cardTopPx - cardHeightPx - 2;
    }
    // Allow the mascot to clip above the work area so the card stays on the caret.
    if (y + cardTopPx < monitor.top)
    {
        y = monitor.top + 2 - cardTopPx;
    }
    if (cardOriginPinned_)
    {
        x = pinnedCardOrigin_.x - cardLeftPx;
        y = pinnedCardOrigin_.y - cardTopPx;
    }
    // Rendering must use the same scale the window is sized with: the ui
    // override replaces GetDpiForWindow (144 inside RDP) so DIPs map exactly
    // onto the pixels computed above. Must land before EnsureForComposition —
    // a freshly created target reads it through DpiForHwnd() — and before the
    // resize below, whose WM_SIZE already presents.
    const FLOAT dpiOverride = scale * 96.0f;
    impl_->window->SetDpiOverride(dpiOverride);
    impl_->resources.SetDpiOverride(dpiOverride);
    // The card is clamped to the work area, but the host around it carries the
    // shadow padding and the 64px bucket slack, so near the right or bottom edge
    // it reached onto the neighbouring monitor. DWM applies a window move and a
    // swap-chain present independently and in no guaranteed order, so a frame
    // can pair either card with either host origin; whatever it put past the
    // card then flashed on the next screen. Cut the host at the work-area edge:
    // nothing can be drawn outside the caret's monitor, whatever DWM pairs up.
    // The card still fits (it was clamped above); only its shadow is trimmed.
    const int hostWidthPx = (std::max)(1, (std::min)(widthPx, monitor.right - x));
    const int hostHeightPx = (std::max)(1, (std::min)(heightPx, monitor.bottom - y));
    // Submission order still decides which stale pairing is likelier. Moving a
    // host left/up before the present, and right/down after it, keeps the
    // stale frame on the side of the card that is already on screen.
    RECT current{};
    DWORD cloaked = 0;
    const bool onScreen =
        IsWindowVisible(hwnd_) && GetWindowRect(hwnd_, &current) && current.top != Global::INVALID_Y &&
        SUCCEEDED(DwmGetWindowAttribute(hwnd_, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked == 0;
    const int firstX = onScreen && x > current.left ? current.left : x;
    const int firstY = onScreen && y > current.top ? current.top : y;
    // WM_SIZE from this resize would present the frame once more right before
    // the explicit Present below; let it only resize the swap chain.
    placingHost_ = true;
    SetWindowPos(hwnd_, HWND_TOPMOST, firstX, firstY, hostWidthPx, hostHeightPx, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    placingHost_ = false;
    const bool drawn = DrawFrame(true);
    // Every setter above invalidated the window, which queued a WM_PAINT that
    // would render the whole card (shadow blur included) a second time. The
    // frame just presented is already current.
    ValidateRect(hwnd_, nullptr);
    if (firstX != x || firstY != y)
    {
        SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
    }
    if (!drawn)
    {
        return false;
    }
    SetCandidateHostCloaked(false);
    // 英文候选模式：DR Dict 弹窗贴着卡片（不是带阴影留白的宿主窗口）的左右边停靠。
    const RECT cardScreen{x + cardLeftPx, y + cardTopPx, x + cardLeftPx + cardWidthPx, y + cardTopPx + cardHeightPx};
    if (drDictDockWord_.empty())
    {
        DrDictDock::Hide();
    }
    else
    {
        DrDictDock::Show(drDictDockWord_, cardScreen);
    }
    // Acceptance trace for the RDP candidate-scale fix: which scale authority
    // won, and the system's own (potentially diverging) DPI values. Coordinates
    // and DPI only — never user input, per the diagnostic logging red lines.
    CAND_DIAG_LOGF(
        L"candidate-d2d place source={} scale={:.3f} hwnd_dpi={} system_dpi={} remote={} caret=({},{}) "
        L"size_px=({},{}) host=({},{}) first=({},{}) on_screen={} card_px=({},{} {}w) monitor=({},{})-({},{})",
        scaleSource == CandidateScaleSource::RdpForeground ? L"rdp-foreground" : L"monitor", scale,
        GetDpiForWindow(hwnd_), GetDpiForSystem(), GetSystemMetrics(SM_REMOTESESSION) ? 1 : 0, caret.x, caret.y,
        hostWidthPx, hostHeightPx, x, y, firstX, firstY, onScreen, x + cardLeftPx, y + cardTopPx, cardWidthPx,
        monitor.left, monitor.top, monitor.right, monitor.bottom);
    return true;
}

FanyImeUi::CandidateFrameResult CandidatePresenter::ShowFromGlobalState(POINT caret)
{
    if (!bound_ || !hwnd_ || !impl_ || !impl_->root)
    {
        return {};
    }
    // A composition can start before the host reports a usable text extent
    // (first focus, or resuming after a long idle). The caret then arrives as
    // (0, INVALID_Y), which placement would clamp into the monitor's work area.
    // Hide even an already-visible host until a real anchor arrives. Preserve
    // the show request so MoveCandidate / the settle timer can place it later.
    if (caret.y == Global::INVALID_Y)
    {
        DrDictDock::Hide();
        CloseContextMenu(false);
        StopAnimationFrames();
        CloakHost();
        FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::AwaitingAnchor);
        CAND_DIAG_LOGF(L"candidate-d2d show deferred: no usable caret anchor ({},{})", caret.x, caret.y);
        return {FanyImeUi::CandidateFrameOutcome::AwaitingAnchor};
    }
    impl_->clickThrough->Change();
    CloseContextMenu(false);
    SkinSelection skin = ReadSkinSelection();
    ApplySkin(skin);
    const FrameInput input = CollectFrameInput(caret, std::move(skin));
    // 减少动画的系统开关可能随时改，每次显示都重读；v1 皮肤从不播放。动画从候选窗出现时起算，
    // 同一次显示里的按键不会让它重头开始。
    impl_->resources.SetAnimationsEnabled(skinAnimates_ && input.systemAnimations);
    if (!animationClockRunning_)
    {
        impl_->animationEpoch = msimeui::DeviceResources::AnimationClock::now();
        impl_->resources.SetAnimationEpoch(impl_->animationEpoch);
        animationClockRunning_ = true;
    }
    impl_->preedit->SetText(input.preedit.text);
    impl_->preedit->SetUnderlineRange(input.preedit.confirmed.start, input.preedit.confirmed.length);
    if (input.preedit.rowHidden)
    {
        impl_->preedit->ClearCaret();
        impl_->preedit->SetHeight(0.0f);
    }
    else
    {
        impl_->preedit->ClearHeight();
        impl_->preedit->SetCaretIndex(input.preedit.caret);
    }
    FillItemsFromUi(input.page);
    impl_->list->SetHoverEnabled(hoverArmed_);
    if (impl_->pager)
    {
        impl_->pager->SetHoverEnabled(hoverArmed_);
    }
    if (impl_->expandBody)
    {
        impl_->expandGrid->SetHoverEnabled(hoverArmed_);
        impl_->expandToggle->SetHoverEnabled(hoverArmed_);
    }
    // 尺寸上限也只算这一次，一路传到 PlaceAndShow，绘制前的重新排版用的就是这份。
    // 横排固定宽度：卡片宽度钉在光标所在屏幕宽度（物理像素）的固定比例上，按本次显示的缩放换成 DIP，
    // 一行放不下的候选不换行，裁掉后回报给工作线程，由它把它们划到下一页。
    // 竖排固定高度：卡片高度同理钉在屏幕高度的固定比例上，候选少的页下面留空，放不下的由下面按高度截断。
    CandidateLayoutInputs layoutInputs = input.layout;
    layoutInputs.cardMinWidthDip = cardMinWidthDip_;
    const CandidateLayoutLimits layoutLimits = ComputeCandidateLayoutLimits(layoutInputs);
    const float maxW = layoutLimits.maxWidthDip;
    const float maxH = layoutLimits.maxHeightDip;
    const bool fixedWidth = layoutLimits.FixedWidth();
    const float fixedCardWidthDip = layoutLimits.fixedCardWidthDip;
    const bool fixedHeight = layoutLimits.FixedHeight();
    const float fixedCardHeightDip = layoutLimits.fixedCardHeightDip;
    // 固定高度时每一行的行高也固定：emoji 或回落字体的字比汉字行高略高，不能让那一行把卡片撑高几像素。
    // 皮肤重新套用时外观会被整份换掉，所以每次显示都对一下。
    if (impl_->list && impl_->list->GetAppearance().uniformRowHeight != fixedHeight)
    {
        msimeui::CandidateList::Appearance appearance = impl_->list->GetAppearance();
        appearance.uniformRowHeight = fixedHeight;
        impl_->list->SetAppearance(std::move(appearance));
    }
    int shownCount = -1;
    float widthDip = 0.0f;
    float heightDip = 0.0f;
    auto layoutRoot = [&]() {
        impl_->root->InvalidateMeasure();
        const msimeui::SizeF measured = impl_->root->MeasureInLayout({maxW, maxH});
        widthDip = (std::max)(measured.width, cardMinWidthDip_ + kShadowPadLeft + kShadowPadRight);
        heightDip = (std::max)(measured.height, 36.0f);
        impl_->root->InvalidateArrange();
        impl_->root->ArrangeInLayout({0.0f, 0.0f, widthDip, heightDip});
    };
    if (impl_->card)
    {
        impl_->card->SetMinWidth(fixedWidth ? fixedCardWidthDip : cardMinWidthDip_);
        if (fixedHeight)
            impl_->card->SetMinHeight(fixedCardHeightDip);
        else
            impl_->card->ClearMinHeight();
    }
    layoutRoot();
    if (fixedWidth && impl_->list)
    {
        const size_t total = impl_->list->GetItemCount();
        const size_t fit = (std::max)(static_cast<size_t>(1), impl_->list->CountItemsOnFirstLine());
        if (fit < total)
        {
            ignoreSelectionCallback_ = true;
            impl_->list->TruncateItems(fit);
            ignoreSelectionCallback_ = false;
            shownCount = static_cast<int>(fit);
            layoutRoot();
        }
    }
    // 字号开得很大时一页候选会高过 maxH：卡片被截在上限以内，列表却排在预编辑行下面、按完整高度往下排，
    // 后面几项会画到卡片外面。只留放得下的那几项，和横排固定宽度一样回报给工作线程，由它把其余的划到下一页。
    // 展开网格自己会滚动，不在此列。
    if (!expanded_ && impl_->list)
    {
        const size_t total = impl_->list->GetItemCount();
        const size_t fit =
            (std::max)(static_cast<size_t>(1), impl_->list->CountItemsEndingAbove(impl_->scene.ListVisibleBottom()));
        if (fit < total)
        {
            ignoreSelectionCallback_ = true;
            impl_->list->TruncateItems(fit);
            ignoreSelectionCallback_ = false;
            shownCount = static_cast<int>(fit);
            layoutRoot();
        }
    }
    if (impl_->card)
    {
        const msimeui::RectF natural = impl_->card->GetBounds();
        const float maxCardWidthDip = (std::max)(cardMinWidthDip_, maxW - kShadowPadLeft - kShadowPadRight);
        const auto held =
            stickyCard_.Apply(input.preedit.marked, input.page->page_index, expanded_, {natural.width, natural.height},
                              {maxCardWidthDip, fitContent_ || fixedWidth, fixedHeight});
        if (held)
        {
            impl_->card->SetMinWidth((std::max)(cardMinWidthDip_, held->width));
            impl_->card->SetMinHeight(held->height);
            layoutRoot();
        }
    }
    hoverArmed_ = false;
    if (!GetCursorPos(&hoverBaseline_))
    {
        hoverBaseline_ = {};
    }
    float cardLeftDip = 0.0f;
    float cardTopDip = 0.0f;
    if (impl_->card)
    {
        const msimeui::RectF card = impl_->card->GetBounds();
        cardLeftDip = card.x;
        cardTopDip = card.y;
    }
    if (!PlaceAndShow(input.anchor, widthDip, heightDip, cardLeftDip, cardTopDip, input.scale, layoutLimits,
                      input.skin.layout == "vertical"))
    {
        return {};
    }
    FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Shown);
    // 后续候选不够填满一屏时，不用等滚动就再要一批。
    RequestMoreExpandedIfNearEnd();
    // PlaceAndShow presented while the host was still being placed; it is placed and shown only now.
    ScheduleAnimationFrame();
    // PlaceAndShow paints synchronously, so the page is on screen now. Echo the generation of the
    // snapshot that was actually rendered (not the latest published one) so a pending digit/space
    // selection can settle against the same page the user is looking at.
    lastShownCount_ = shownCount;
    return {FanyImeUi::CandidateFrameOutcome::Shown, input.page->generation, input.page->page_start, shownCount};
}

int CandidatePresenter::LastShownCount() const
{
    return lastShownCount_;
}

void CandidatePresenter::SetPinnedCardOrigin(const POINT *origin)
{
    cardOriginPinned_ = origin != nullptr;
    pinnedCardOrigin_ = origin ? *origin : POINT{};
}

void CandidatePresenter::Hide()
{
    DrDictDock::Hide();
    cardOriginPinned_ = false;
    if (!hwnd_)
    {
        return;
    }
    if (impl_ && impl_->clickThrough)
    {
        impl_->clickThrough->Dismiss();
    }
    CloseContextMenu(false);
    StopAnimationFrames();
    animationClockRunning_ = false;
    FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Hidden);
    hoverArmed_ = false;
    wheelDeltaAccumulator_ = 0;
    SetExpanded(false);
    if (impl_ && impl_->list)
    {
        impl_->list->SetHoverEnabled(false);
    }
    if (impl_ && impl_->pager)
    {
        impl_->pager->SetHoverEnabled(false);
    }
    if (impl_ && impl_->expandBody)
    {
        impl_->expandGrid->SetHoverEnabled(false);
        impl_->expandToggle->SetHoverEnabled(false);
    }
    // Cloaking keeps the swap chain's last frame. The next show presents and
    // then uncloaks, but DWM may compose the uncloaked host before it latches
    // that present: one frame of the previous card at the new origin. After a
    // wide card, a narrower one clamped to the right screen edge sits further
    // right, so the stale card spilled onto the next monitor. Leave nothing
    // behind to show.
    PresentEmptyFrame();
    CloakHost();
    lastHostWidthPx_ = 0;
    lastHostHeightPx_ = 0;
    stickyCard_.Reset();
    SetWindowPos(hwnd_, nullptr, 0, Global::INVALID_Y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    CancelPresentRetry();
}

void CandidatePresenter::CancelPresentRetry()
{
    if (impl_)
    {
        impl_->recovery.Reset();
    }
}

void CandidatePresenter::Present()
{
    DrawFrame(false);
}

bool CandidatePresenter::DrawFrame(bool revealing)
{
    if (!bound_ || !hwnd_ || !impl_ || !impl_->window)
    {
        return false;
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const UINT width = static_cast<UINT>((std::max)(1L, rc.right));
    const UINT height = static_cast<UINT>((std::max)(1L, rc.bottom));
    if (impl_->resources.UsesBackdropComposition() && !impl_->resources.EnsureForComposition(hwnd_))
    {
        // 建不起 Windows.UI.Composition：本次运行退回交换链，并让下一次 ApplySkin 换回不透明底色。
        CAND_DIAG_LOGF(L"candidate-d2d backdrop composition unavailable, falling back to swap chain hr={:#010x}",
                       static_cast<std::uint32_t>(impl_->resources.LastError()));
        backdropUnavailable_ = true;
        backdropActive_ = false;
        lastSkinFingerprint_.clear();
        impl_->resources.SetBackdropComposition(false);
    }
    FanyImeUi::CandidateOutline outline;
    // BeginFrame inside samples the animation clock and starts the next-frame deadline over.
    const auto paint = [this, width, height, &outline]() {
        impl_->frameTime = msimeui::DeviceResources::AnimationClock::now();
        impl_->resources.SetFrameTime(impl_->frameTime);
        ID2D1RenderTarget *target = impl_->resources.GetRenderTarget();
        target->Clear(D2D1::ColorF(0, 0.0f));
        if (msimeui::Scene *scene = impl_->window->GetScene())
        {
            const float dpi = impl_->window->GetDpi();
            float layoutW = msimeui::PixelsToDips(static_cast<float>(width), dpi);
            float layoutH = msimeui::PixelsToDips(static_cast<float>(height), dpi);
            // Host HWND is larger than the card (shadow padding, 64px buckets, and a
            // grow-only size while typing). Stretching the scene to that HWND fills
            // the rounded card with empty space. Keep layout at the measured DIP size.
            if (lastLayoutWidthDip_ > 0.0f && lastLayoutHeightDip_ > 0.0f)
            {
                if (!impl_->hostExpandedForMenu)
                {
                    layoutW = lastLayoutWidthDip_;
                    layoutH = lastLayoutHeightDip_;
                }
                else
                {
                    // The grown host gives the popup its room, but it must never give
                    // the card less than it was measured with: next to the right or
                    // bottom screen edge PlaceAndShow trims the host below the
                    // measured size, and the plan cannot grow it past the work area,
                    // so the client alone would re-measure the card narrower and wrap
                    // the candidate row. The scene shifts the root by the offset, so
                    // the card needs its measured size past that offset.
                    layoutW = (std::max)(layoutW, lastLayoutWidthDip_ + impl_->menuContentOffsetDip.x);
                    layoutH = (std::max)(layoutH, lastLayoutHeightDip_ + impl_->menuContentOffsetDip.y);
                }
            }
            scene->EnsureLayout({layoutW, layoutH});
            scene->Render(impl_->resources);
        }
        if (backdropActive_ && impl_->card)
        {
            // 和这一帧的内容同一次提交，卡片怎么伸缩毛玻璃都贴着它。
            impl_->resources.SetBackdrop(impl_->card->GetBounds(), backdropRadiusDip_);
        }
        outline = Outline();
        impl_->clickThrough->BeforePresent(outline);
    };
    FanyImeUi::CandidatePresentFailure incomplete{};
    if (const auto failure = FanyImeUi::DrawCandidateFrame(impl_->resources, hwnd_, width, height, paint,
                                                           impl_->recovery.ShowIncomplete() ? &incomplete : nullptr))
    {
        LogPresentFailure(*failure);
        impl_->recovery.Failed(revealing, failure->drawError);
        return false;
    }
    if (incomplete.step)
    {
        // 这一帧照样呈现并算作显示了，内容可能不完整。
        LogPresentFailure(incomplete);
    }
    impl_->recovery.Succeeded(revealing, !incomplete.step);
    impl_->clickThrough->AfterPresent(outline);
    ScheduleAnimationFrame();
    return true;
}

FanyImeUi::CandidateOutline CandidatePresenter::Outline() const
{
    const float scale = impl_->window->GetDpi() / 96.0f;
    const auto pixels = [scale](const msimeui::RectF &rect) {
        constexpr float kRounding = 0.01f;
        return RECT{static_cast<LONG>(std::floor(rect.x * scale + kRounding)),
                    static_cast<LONG>(std::floor(rect.y * scale + kRounding)),
                    static_cast<LONG>(std::ceil((rect.x + rect.width) * scale - kRounding)),
                    static_cast<LONG>(std::ceil((rect.y + rect.height) * scale - kRounding))};
    };
    FanyImeUi::CandidateOutline outline;
    float radiusDip = 0.0f;
    const msimeui::RectF card = impl_->scene.CardOutline(radiusDip);
    outline.card = pixels(card);
    outline.radiusPx = radiusDip * scale;
    for (const msimeui::RectF &part : impl_->scene.PartsPastCard())
    {
        outline.extras.push_back(pixels(part));
    }
    const auto keepMenu = [&](const msimeui::Popup &popup) {
        const msimeui::Thickness reach = msimeui::Popup::BuiltInShadowReach();
        const msimeui::RectF bounds = popup.GetBounds();
        outline.extras.push_back(
            pixels({bounds.x - reach.left, bounds.y - reach.top, bounds.width + reach.left + reach.right,
                    bounds.height + reach.top + reach.bottom}));
    };
    if (impl_->contextMenuOpen && impl_->contextMenu)
    {
        keepMenu(*impl_->contextMenu);
    }
    if (impl_->contextSubmenuOpen && impl_->contextSubmenu)
    {
        keepMenu(*impl_->contextSubmenu);
    }
    outline.paintsOutside = impl_->scene.PaintsOutsideCard();
    const msimeui::Scene *scene = impl_->window->GetScene();
    if (const auto deadline = scene ? scene->GetNextFrameDeadline() : std::nullopt)
    {
        outline.animationFrame = deadline->time_since_epoch().count();
    }
    return outline;
}

void CandidatePresenter::CloakHost()
{
    if (impl_ && impl_->clickThrough)
    {
        impl_->clickThrough->Dismiss();
    }
    SetCandidateHostCloaked(true);
}

void CandidatePresenter::ScheduleAnimationFrame()
{
    if (!hwnd_ || !impl_ || !impl_->window)
    {
        return;
    }
    const msimeui::Scene *scene = impl_->window->GetScene();
    const auto deadline = scene ? scene->GetNextFrameDeadline() : std::nullopt;
    // While placing, PlaceAndShow presents and schedules once the host is visible; a hidden or
    // parked host has nothing on screen to animate.
    if (!deadline || placingHost_ || !FanyNamedPipe::IsCandidateWindowOnScreen() || !IsWindowVisible(hwnd_))
    {
        StopAnimationFrames();
        return;
    }
    const auto wait =
        std::chrono::ceil<std::chrono::milliseconds>(*deadline - msimeui::DeviceResources::AnimationClock::now());
    const UINT delay = static_cast<UINT>((std::clamp)(wait.count(), static_cast<long long>(USER_TIMER_MINIMUM),
                                                      static_cast<long long>(USER_TIMER_MAXIMUM)));
    // One shot per frame, replacing any pending one. A little slack lets Windows batch the wake-up
    // with others without visibly changing the frame timing.
    SetCoalescableTimer(hwnd_, kCandidateAnimationTimerId, delay, nullptr, (std::min)(delay / 10U, 8U));
}

void CandidatePresenter::StopAnimationFrames()
{
    if (hwnd_)
    {
        KillTimer(hwnd_, kCandidateAnimationTimerId);
    }
}

void CandidatePresenter::PresentEmptyFrame()
{
    // 目标已经因为绘制失败丢掉时，屏上没有可清的旧帧。
    if (!bound_ || !impl_ || !impl_->resources.GetRenderTarget())
    {
        return;
    }
    std::optional<FanyImeUi::CandidatePresentFailure> failure;
    if (!impl_->resources.BeginDraw())
    {
        failure = {L"empty-begin-draw", impl_->resources.LastError()};
    }
    else
    {
        impl_->resources.GetRenderTarget()->Clear(D2D1::ColorF(0, 0.0f));
        impl_->resources.SetBackdrop({}, 0.0f);
        if (const HRESULT hr = impl_->resources.EndDraw(); FAILED(hr))
        {
            failure = {L"empty-end-draw", hr};
        }
        else if (const HRESULT presented = impl_->resources.Present(); FAILED(presented))
        {
            failure = {L"empty-present", presented};
        }
    }
    if (failure)
    {
        LogPresentFailure(*failure);
        impl_->resources.DiscardTarget();
    }
}

void CandidatePresenter::ArmHoverIfPointerMoved()
{
    POINT now{};
    if (!GetCursorPos(&now))
    {
        return;
    }
    const int dx = now.x - hoverBaseline_.x;
    const int dy = now.y - hoverBaseline_.y;
    if (dx * dx + dy * dy < 4)
    {
        return;
    }
    hoverArmed_ = true;
    if (impl_ && impl_->list)
    {
        impl_->list->SetHoverEnabled(true);
    }
    if (impl_ && impl_->pager)
    {
        impl_->pager->SetHoverEnabled(true);
    }
    if (impl_ && impl_->expandBody)
    {
        impl_->expandGrid->SetHoverEnabled(true);
        impl_->expandToggle->SetHoverEnabled(true);
    }
}

void CandidatePresenter::NoteHoverOverItem(POINT clientPoint)
{
    // 指针只是从候选窗上划过不算选词，要真的停到某个候选上才冻结这一页的顺序。
    const std::uint64_t generation = FanyNamedPipe::LastPaintedCandidatePageGeneration();
    if (generation == hoverNotedGeneration_ || !impl_ || !impl_->list || !impl_->window)
    {
        return;
    }
    const msimeui::PointF point = impl_->window->ClientPixelsToDips(clientPoint);
    for (size_t index = 0; impl_->list->GetItem(index) != nullptr; ++index)
    {
        const msimeui::RectF bounds = impl_->list->GetItemBounds(index);
        if (point.x >= bounds.x && point.x < bounds.x + bounds.width && point.y >= bounds.y &&
            point.y < bounds.y + bounds.height)
        {
            FanyNamedPipe::NoteCandidateUiInteraction(generation);
            hoverNotedGeneration_ = generation;
            return;
        }
    }
}

bool CandidatePresenter::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!bound_ || !impl_ || !impl_->window)
    {
        return false;
    }
    switch (message)
    {
    case WM_ERASEBKGND:
        return true;
    case WM_WINDOWPOSCHANGED:
        impl_->clickThrough->Follow();
        return false;
    case WM_DESTROY:
        impl_->clickThrough->Dismiss();
        return false;
    case WM_TIMER:
        if (wParam == kCandidatePresentRetryTimerId)
        {
            // SetTimer 是周期定时器，一次重试只跑一次。
            KillTimer(hwnd_, kCandidatePresentRetryTimerId);
            impl_->recovery.RetryDue();
            return true;
        }
        if (impl_->clickThrough->TakeSettleTimer(wParam))
        {
            if (FanyNamedPipe::IsCandidateWindowOnScreen() && !ime_windows_detail::IsHostWindowCloaked(hwnd_))
            {
                impl_->clickThrough->Clip(Outline(), impl_->window->GetDpi());
            }
            return true;
        }
        if (wParam != kCandidateAnimationTimerId)
        {
            return false;
        }
        // One-shot: the Present below schedules the next frame if anything still animates.
        StopAnimationFrames();
        if (FanyNamedPipe::IsCandidateWindowOnScreen() && !placingHost_)
        {
            Present();
        }
        return true;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        Present();
        EndPaint(hwnd_, &ps);
        return true;
    }
    case WM_SIZE:
        if (FanyNamedPipe::IsCandidateWindowOnScreen())
        {
            impl_->resources.Resize(static_cast<UINT>(LOWORD(lParam)), static_cast<UINT>(HIWORD(lParam)));
            if (!placingHost_)
            {
                Present();
            }
        }
        return true;
    case WM_MOUSEMOVE:
        ArmHoverIfPointerMoved();
        if (!hoverArmed_ && !(impl_ && impl_->contextMenuOpen))
        {
            return true;
        }
        if (hoverArmed_)
        {
            NoteHoverOverItem(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MOUSELEAVE:
        if (FanyImeUi::DispatchHostPointerMessage(*impl_->window, message, wParam, lParam) ==
            FanyImeUi::HostRepaint::Now)
        {
            Present();
        }
        return true;
    case WM_MOUSEWHEEL: {
        if (impl_->expandBody && expanded_)
        {
            // 卷轴展开皮肤展开时：滚轮上下滚动面板，不翻页，也不受「滚轮翻页」开关约束。
            // 收起时和其他皮肤一样按下面的规则翻页。
            wheelDeltaAccumulator_ = 0;
            if (!FanyNamedPipe::IsCandidateWindowOnScreen())
            {
                return true;
            }
            if (impl_->contextMenuOpen)
            {
                CloseContextMenu(true);
                return true;
            }
            ScrollExpanded(GET_WHEEL_DELTA_WPARAM(wParam));
            return true;
        }
        if (!GetConfiguredPagingMouseWheelEnabled())
        {
            // Leave the message to DefWindowProc, exactly as before the feature
            // existed. WM_PAGE_CANDIDATE checks the same setting for both hosts;
            // this early-out only keeps a disabled wheel from being swallowed.
            wheelDeltaAccumulator_ = 0;
            return false;
        }
        if (!FanyNamedPipe::IsCandidateWindowOnScreen())
        {
            // Hide() only parks the host off-screen, so a wheel message posted
            // just before the page went away can still arrive here.
            wheelDeltaAccumulator_ = 0;
            return true;
        }
        if (impl_->contextMenuOpen)
        {
            // Scrolling dismisses the open context menu and consumes the event.
            wheelDeltaAccumulator_ = 0;
            CloseContextMenu(true);
            return true;
        }
        const CandidateWheel::PagingSteps steps =
            CandidateWheel::ConsumeWheelDelta(wheelDeltaAccumulator_, GET_WHEEL_DELTA_WPARAM(wParam), WHEEL_DELTA);
        // Route through the host WndProc like every other candidate UI action
        // instead of reaching into the IPC layer from the window layer.
        if (steps.page_up > 0)
        {
            PostMessageW(hwnd_, WM_PAGE_CANDIDATE, CANDIDATE_PAGE_PREVIOUS, steps.page_up);
        }
        if (steps.page_down > 0)
        {
            PostMessageW(hwnd_, WM_PAGE_CANDIDATE, CANDIDATE_PAGE_NEXT, steps.page_down);
        }
        return true;
    }
    default:
        return false;
    }
}

CandidatePresenter::~CandidatePresenter() = default;

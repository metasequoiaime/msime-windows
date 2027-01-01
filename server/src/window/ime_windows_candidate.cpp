// 候选窗宿主的窗口过程：显示 / 隐藏 / 移动消息与去重、隐藏宽限、DPI 变化、状态切换转发、
// 配置同步定时器，以及候选上的鼠标动作。
#include "window/ime_windows_internal.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "config/ime_config_change_tracker.h"
#include "conversion/chinese_converter.h"
#include "ipc/ipc.h"
#include "config/host_settings_view.h"
#include "ime_windows.h"
#include "window/candidate_presenter.h"
#include "window/candidate_caret_follow_policy.h"
#include "window/floating_toolbar_presenter.h"
#include "window/caret_fallback.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <fmt/xchar.h>
#include "utils/window_utils.h"
#include "utils/dr_dict_lookup.h"
#include "utils/dr_dict_lookup_policy.h"
#include "ipc/event_listener.h"
#include "utils/ime_utils.h"
#include "typing/published_composition.h"
#include "log/candidate_diag_log.h"
#include "voice-input/voice_input_service.h"

using namespace ime_windows_detail;

namespace
{
struct CandidatePlacementState
{
    int last_caret_x = Global::INVALID_Y;
    int last_caret_y = Global::INVALID_Y;
    bool session_anchor_valid = false;
    POINT session_anchor{};
    // SetWindowPos on the candidate host can synchronously deliver WM_DPICHANGED on
    // the same call stack (hide, cross-monitor moves). Applying the suggested rect
    // from that handler races the hide and can recurse until the UI thread stalls —
    // seen when switching apps.
    int dpi_change_suppress_count = 0;
};
CandidatePlacementState g_candidate_placement;

struct SuppressCandidateDpiChange
{
    SuppressCandidateDpiChange()
    {
        ++g_candidate_placement.dpi_change_suppress_count;
    }
    ~SuppressCandidateDpiChange()
    {
        --g_candidate_placement.dpi_change_suppress_count;
    }
    SuppressCandidateDpiChange(const SuppressCandidateDpiChange &) = delete;
    SuppressCandidateDpiChange &operator=(const SuppressCandidateDpiChange &) = delete;
};

// WM_DPICHANGED must remasure even when the caret has not moved.
std::atomic<bool> g_candidate_force_layout{false};
// A WM_HIDE_MAIN_WINDOW is armed on TIMER_ID_CANDIDATE_HIDE_GRACE rather than
// applied straight away; a show inside the grace window cancels it.
bool g_candidate_hide_pending = false;
// Last frame actually painted, used to drop duplicate shows. Cleared on hide so
// the next session always paints.
std::wstring g_last_rendered_candidate_signature;
ULONGLONG g_last_rendered_candidate_tick = 0;
FanyImeUi::FirstKeyPlacement g_first_key_placement;

// Server-side caret lookup for compositions whose TSF anchor stays unresolved.
// The generation changes on every hide, so a lookup finishing after its
// composition ended is dropped.
const UINT WM_CANDIDATE_CARET_FALLBACK = RegisterWindowMessageW(L"WM_CANDIDATE_CARET_FALLBACK");
uint32_t g_caret_fallback_generation = 0;
bool g_caret_fallback_armed = false;
int g_caret_fallback_attempts = 0;
bool g_caret_fallback_valid = false;
POINT g_caret_fallback_anchor{};
// The card sits on the fallback anchor, so the first real TSF anchor must still
// be placed even though position locking would otherwise ignore it.
bool g_caret_fallback_placed = false;
// Last resort when no lookup found a caret: the card is pinned to the screen
// corner. Retries still run, and a caret found later replaces the corner.
bool g_caret_fallback_pinned = false;

void ArmCaretFallback(HWND hwnd)
{
    const bool resolved = g_caret_fallback_valid && !g_caret_fallback_pinned;
    if (Global::caret_anchor.Load().y != Global::INVALID_Y || resolved || g_caret_fallback_armed ||
        g_caret_fallback_attempts >= kCandidateCaretFallbackMaxAttempts)
    {
        return;
    }
    g_caret_fallback_armed = true;
    SetTimer(hwnd, TIMER_ID_CANDIDATE_CARET_FALLBACK, kCandidateCaretFallbackDelayMs, nullptr);
}

void UnpinCaretFallback()
{
    if (g_caret_fallback_pinned)
    {
        g_caret_fallback_pinned = false;
        CandidatePresenter::Instance().SetPinnedCardOrigin(nullptr);
    }
}

void ResetCaretFallback(HWND hwnd)
{
    KillTimer(hwnd, TIMER_ID_CANDIDATE_CARET_FALLBACK);
    ++g_caret_fallback_generation;
    g_caret_fallback_armed = false;
    g_caret_fallback_attempts = 0;
    g_caret_fallback_valid = false;
    g_caret_fallback_placed = false;
    UnpinCaretFallback();
}

// Puts the card's top-left at (2,2) on the foreground window's monitor.
void PinCandidateToScreenCorner(HWND hwnd)
{
    if (g_caret_fallback_pinned || !FanyNamedPipe::IsCandidateWindowOnScreen() ||
        Global::caret_anchor.Load().y != Global::INVALID_Y)
    {
        return;
    }
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    if (!GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &monitorInfo))
    {
        return;
    }
    const POINT corner{monitorInfo.rcMonitor.left + kCandidateCornerFallbackInsetPx,
                       monitorInfo.rcMonitor.top + kCandidateCornerFallbackInsetPx};
    g_caret_fallback_valid = true;
    g_caret_fallback_pinned = true;
    g_caret_fallback_anchor = corner;
    CandidatePresenter::Instance().SetPinnedCardOrigin(&corner);
    CAND_DIAG_LOGF(L"caret-fallback pinned to screen corner ({},{})", corner.x, corner.y);
    FineTuneWindow(hwnd);
}

void NotePlacedCandidateCaret(POINT layoutCaret)
{
    g_candidate_placement.last_caret_x = layoutCaret.x;
    g_candidate_placement.last_caret_y = layoutCaret.y;
    g_caret_fallback_placed = g_caret_fallback_valid && Global::caret_anchor.Load().y == Global::INVALID_Y;
}

// DR Dict 查词快捷键的弹窗位置：候选窗本该在的那个光标锚点，取法与 GetCandidateLayoutCaret 同序
// （TSF 光标 → 不跟随光标时的会话锚点 → UIA 兜底光标），但只读、不改任何状态。屏幕角落那个最后兜底
// 不是光标，不算；都没有时返回空，由调用方退回鼠标位置。
std::optional<RECT> DictionaryLookupCaret()
{
    std::optional<POINT> anchor;
    const POINT caret = Global::caret_anchor.Load();
    if (caret.y != Global::INVALID_Y)
    {
        anchor = !GetConfiguredCandidateWindowFollowCursor() && g_candidate_placement.session_anchor_valid
                     ? g_candidate_placement.session_anchor
                     : caret;
    }
    else if (g_caret_fallback_valid && !g_caret_fallback_pinned)
    {
        anchor = g_caret_fallback_anchor;
    }
    if (!anchor)
    {
        return std::nullopt;
    }
    const DrDictLookup::CaretRect line =
        DrDictLookup::CaretRectFromAnchor(anchor->x, anchor->y, static_cast<double>(GetScaleForPoint(*anchor)));
    return RECT{line.left, line.top, line.right, line.bottom};
}
} // namespace

namespace ime_windows_detail
{
POINT GetCandidateLayoutCaret()
{
    POINT caret = Global::caret_anchor.Load();
    if (caret.y == Global::INVALID_Y)
    {
        return g_caret_fallback_valid ? g_caret_fallback_anchor : caret;
    }
    if (g_caret_fallback_valid)
    {
        // TSF caught up; its anchor is the accurate one.
        g_caret_fallback_valid = false;
        UnpinCaretFallback();
        CAND_DIAG_LOGF(L"caret-fallback superseded by tsf anchor ({},{})", caret.x, caret.y);
    }
    if (GetConfiguredCandidateWindowFollowCursor())
    {
        return caret;
    }
    if (!g_candidate_placement.session_anchor_valid)
    {
        g_candidate_placement.session_anchor = caret;
        g_candidate_placement.session_anchor_valid = true;
        CAND_DIAG_LOGF(L"candidate-position anchor-captured caret=({},{})", caret.x, caret.y);
    }
    return g_candidate_placement.session_anchor;
}

bool IsCandidateHostPaintedVisible(HWND hwnd)
{
    if (!hwnd || !FanyNamedPipe::IsCandidateWindowOnScreen() || Global::caret_anchor.Load().y == Global::INVALID_Y)
    {
        return false;
    }
    RECT windowRect{};
    if (!GetWindowRect(hwnd, &windowRect) || windowRect.top == Global::INVALID_Y)
    {
        return false;
    }
    return !IsHostWindowCloaked(hwnd) && MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != nullptr;
}

bool CandidateCaretNeedsStableFollow(HWND hwnd, POINT caret)
{
    if (g_candidate_placement.last_caret_x == Global::INVALID_Y ||
        g_candidate_placement.last_caret_y == Global::INVALID_Y || g_caret_fallback_placed)
    {
        return true;
    }

    POINT previous{g_candidate_placement.last_caret_x, g_candidate_placement.last_caret_y};
    if (MonitorFromPoint(previous, MONITOR_DEFAULTTONEAREST) != MonitorFromPoint(caret, MONITOR_DEFAULTTONEAREST))
    {
        return true;
    }

    // Following every horizontal glyph advance makes the card move and
    // re-layout continuously. Keep it anchored on the current text line; a real
    // line change or vertical scroll still follows after the settle timer.
    // 例外：组字首键时有的宿主先报上一处的旧位置，之后才报本行的真实位置。
    return FanyImeUi::ShouldFollowCandidateCaret(previous, caret, QueryHalfScreenDipLimitsForPoint(caret).scale,
                                                 IsCandidateHostPaintedVisible(hwnd),
                                                 g_first_key_placement.AwaitsCaretCorrection());
}
} // namespace ime_windows_detail

namespace
{
bool ShowCandidateFrame(POINT caret)
{
    const FanyImeUi::CandidateFrameResult frame = CandidatePresenter::Instance().ShowFromGlobalState(caret);
    FanyImeUi::ReportCandidateFrame(frame, FanyNamedPipe::NoteCandidatePagePainted,
                                    FanyNamedPipe::EnqueueCandidatePageFitted);
    return frame.Shown();
}
} // namespace

// Re-lays out the candidate window at the current caret anchor.
int FineTuneWindow(HWND /*hwnd*/)
{
    const POINT layoutCaret = GetCandidateLayoutCaret();
    if (CandidatePresenter::Instance().IsBound())
    {
        ShowCandidateFrame(layoutCaret);
        NotePlacedCandidateCaret(layoutCaret);
    }
    return 0;
}

namespace
{
std::string TranslationDisplaySignature()
{
    return std::string{GetConfiguredCandidateTranslationShowPos() ? '1' : '0',
                       GetConfiguredCandidateTranslationSingleSense() ? '1' : '0',
                       GetConfiguredEnglishCandidateTranslationShowPos() ? '1' : '0',
                       GetConfiguredEnglishCandidateTranslationSingleSense() ? '1' : '0',
                       GetConfiguredCandidateTranslationPhonetics() ? '1' : '0',
                       GetConfiguredEnglishCandidatePhonetics() ? '1' : '0'};
}

struct ConfigSyncSnapshot
{
    SchemeType input_scheme = GetConfiguredActiveInputScheme();
    std::decay_t<decltype(GetConfiguredLanguageSwitchTarget())> language_switch_target =
        GetConfiguredLanguageSwitchTarget();
    std::string shuangpin_schema = GetConfiguredShuangpinSchema();
    std::string character_set = GetConfiguredCharacterSet();
    std::string translation_display = TranslationDisplaySignature();
    std::string layout = GetConfiguredCandidateWindowLayout();
    std::string candidate_skin = GetConfiguredCandidateSkin();
    bool fit_content = GetConfiguredCandidateWindowFitContent();
    bool single_line = GetConfiguredCandidateWindowSingleLine();
    bool fixed_width = GetConfiguredCandidateWindowFixedWidth();
    double fixed_width_ratio = GetConfiguredCandidateWindowFixedWidthRatio();
    bool fixed_height = GetConfiguredCandidateWindowFixedHeight();
    double fixed_height_ratio = GetConfiguredCandidateWindowFixedHeightRatio();
    bool floating_toolbar = GetConfiguredFloatingToolbarEnabled();
    bool caret_state_indicator = GetConfiguredCaretStateIndicatorEnabled();
    FloatingToolbarItemsConfig floating_toolbar_items = GetConfiguredFloatingToolbarItems();
    double floating_toolbar_scale = GetConfiguredFloatingToolbarScale();
    int floating_toolbar_font_size = GetConfiguredFloatingToolbarFontSize();
    bool floating_toolbar_auto_hide = GetConfiguredFloatingToolbarAutoHide();
    bool floating_toolbar_edge_hide = GetConfiguredFloatingToolbarEdgeHide();
    int floating_toolbar_auto_hide_delay = GetConfiguredFloatingToolbarAutoHideDelay();
    bool floating_toolbar_shadow = GetConfiguredFloatingToolbarShadow();
    bool cloud_candidates = GetConfiguredCloudCandidatesEnabled();
    bool comma_period = GetConfiguredPagingCommaPeriodEnabled();
    bool smart_punctuation = GetConfiguredSmartPunctuationEnabled();
    bool smart_punctuation_space_convert = GetConfiguredSmartPunctuationSpaceConvertEnabled();
    bool smart_punctuation_direct_digit = GetConfiguredSmartPunctuationDirectDigitEnabled();
    bool smart_punctuation_direct_letter = GetConfiguredSmartPunctuationDirectLetterEnabled();
    bool smart_punctuation_repeat_to_chinese = GetConfiguredSmartPunctuationRepeatToChineseEnabled();
    bool paired_punctuation = GetConfiguredPairedPunctuationEnabled();
    std::wstring fullwidth_follows_language = FormatFullwidthFollowsLanguageWorkerPayload();
    bool discard_spelling_on_blur = GetConfiguredDiscardSpellingOnBlurEnabled();
    std::wstring enumeration_comma = FormatEnumerationCommaWorkerPayload();
    std::wstring horizontal_arrow_selection = FormatHorizontalArrowSelectionWorkerPayload();
    std::string punctuation_lock = GetConfiguredPunctuationLock();
    bool tsf_diagnostic_log = GetConfiguredTsfDiagnosticLogEnabled();
    bool statistics_enabled = GetConfiguredStatisticsEnabled();
    bool ai_assistant_enabled = GetConfiguredAiAssistant().enabled;
    std::wstring mid_sentence_helpcode = FormatMidSentenceHelpcodeWorkerPayload();
    std::wstring mid_sentence_helpcode_semicolon = FormatMidSentenceHelpcodeSemicolonWorkerPayload();
    std::wstring direct_helpcode = FormatDirectHelpcodeWorkerPayload();
    std::wstring direct_helpcode_end_trigger = FormatDirectHelpcodeEndTriggerWorkerPayload();
    std::wstring paging_helpcode = FormatPagingHelpcodeWorkerPayload();
    std::wstring v_mode = FormatVModeWorkerPayload();
    std::wstring date_time_mode = FormatDateTimeModeWorkerPayload();
    std::wstring chinese_ascii_spacing = FormatChineseAsciiSpacingWorkerPayload();
    std::wstring candidate_select_keys = FormatCandidateSelectKeysWorkerPayload();
    std::wstring mid_sentence_helpcode_uppercase = FormatMidSentenceHelpcodeUppercaseWorkerPayload();
    std::wstring end_helpcode_triggers = FormatEndHelpcodeTriggersWorkerPayload();
    std::wstring paging_worker_payload = FormatPagingCommaPeriodWorkerPayload();
    std::string theme_mode = GetConfiguredThemeMode();
    std::string theme_cand = GetConfiguredThemeCand();
    std::string theme_ftb = GetConfiguredThemeFtb();
    std::string theme_menu = GetConfiguredThemeMenu();
    std::string font = GetConfiguredCandidateFont();
    std::string japanese_font = GetConfiguredCandidateJapaneseFont();
    std::string english_font = GetConfiguredCandidateEnglishFont();
    std::string default_font = GetConfiguredCandidateDefaultFont();
    int font_size = GetConfiguredCandidateFontSize();
    int preedit_font_size = GetConfiguredCandidateWindowPreeditFontSize();
    std::string translation_font = GetConfiguredCandidateTranslationFont();
    int translation_font_size = GetConfiguredCandidateTranslationFontSize();
    std::string cand_text_color = GetConfiguredCandidateTextColor();
    std::string first_color = GetConfiguredFirstCandidateTextColor();
    bool first_background = GetConfiguredFirstCandidateBackground();
    std::decay_t<decltype(GetConfiguredJapanesePreeditStyle(true))> japanese_candidate_style =
        GetConfiguredJapanesePreeditStyle(true);
    std::decay_t<decltype(FanyNamedPipe::TemporaryJapanesePolicy())> temporary_japanese_policy =
        FanyNamedPipe::TemporaryJapanesePolicy();
    VoiceInputConfig voice_input = GetConfiguredVoiceInput();
};

constexpr UINT kConfigSyncRetryMs = 300;

// Only the candidate window thread calls this, so the tracker belongs to that thread. It compares with
// what this function acted on last, not with what was loaded before its own reload: any thread may
// have reloaded in between.
void SyncConfiguredState(HWND hwnd, bool apply_input_scheme)
{
    static ImeConfigChangeTracker<ConfigSyncSnapshot> tracker;
    const std::optional<ConfigSyncSnapshot> previous = tracker.Poll([] { return ConfigSyncSnapshot{}; });
    // Neither a load in progress elsewhere nor a save its writer still holds locked raises another notification.
    if (tracker.LastPollMissed() || ImeConfigReloadPending())
        SetTimer(hwnd, TIMER_ID_CONFIG_SYNC, kConfigSyncRetryMs, nullptr);
    else
        KillTimer(hwnd, TIMER_ID_CONFIG_SYNC);
    if (previous)
        RepublishHostSettings();
    BroadcastHostSettingsIfChanged();
    if (previous)
        SyncFloatingToolbarListeners();
    if (!previous)
    {
        if (apply_input_scheme)
            ApplyConfiguredInputScheme();
        return;
    }
    // 下面入队的任务会按新字形换写法，切到繁体时先在后台载入转换字典。
    if (previous->character_set != GetConfiguredCharacterSet() && GetConfiguredCharacterSet() == "traditional")
        ChineseConverter::PreloadInBackground();
    FanyNamedPipe::EnqueueApplyCandidatePageSizeTask();
    // ApplyConfiguredInputScheme broadcasts the policy with the rest of the mode state.
    const bool scheme_applied = apply_input_scheme || previous->input_scheme != GetConfiguredActiveInputScheme();
    if (apply_input_scheme)
        ApplyConfiguredInputScheme();
    else if (scheme_applied)
    {
        // The active scheme also follows the runtime Chinese/Japanese switch, whose session is already in place.
        // Rebuild only a session that does not match, or a letter typed since the switch would be dropped.
        FanyNamedPipe::EnqueueEnsureInputSessionMatchesConfigTask();
        UpdateFtbInputModeState(GetActiveInputMode() == "japanese" ? 1 : 0);
        BroadcastConfiguredInputModeState();
    }
    if (previous->shuangpin_schema != GetConfiguredShuangpinSchema())
        ApplyConfiguredShuangpinSchema();
    if (!scheme_applied && previous->temporary_japanese_policy != FanyNamedPipe::TemporaryJapanesePolicy())
        BroadcastToTsfWorkerThreadViaNamedpipe(FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged,
                                               FanyNamedPipe::TemporaryJapanesePolicyPayload());
    if (previous->language_switch_target != GetConfiguredLanguageSwitchTarget())
        BroadcastLanguageSwitchState();
    if (previous->character_set != GetConfiguredCharacterSet())
    {
        UpdateFtbCharacterSetState();
    }
    if (previous->character_set != GetConfiguredCharacterSet() ||
        previous->translation_display != TranslationDisplaySignature())
    {
        FanyNamedPipe::EnqueueRefreshCandidatePageTask();
    }
    // 候选窗由皮肤指纹在下一次显示时重新套用；常驻的工具栏跟着候选窗皮肤走，要立刻刷新。
    // 外部皮肤可能只声明了部分布局，换布局后皮肤是否生效会变，所以布局变了也要刷新。
    if (previous->layout != GetConfiguredCandidateWindowLayout() ||
        previous->fit_content != GetConfiguredCandidateWindowFitContent())
        ApplyConfiguredUiThemes();
    if (previous->candidate_skin != GetConfiguredCandidateSkin() || previous->theme_mode != GetConfiguredThemeMode() ||
        previous->theme_cand != GetConfiguredThemeCand() || previous->theme_ftb != GetConfiguredThemeFtb() ||
        previous->theme_menu != GetConfiguredThemeMenu())
    {
        ApplyConfiguredUiThemes();
    }
    if (FanyNamedPipe::IsCandidateWindowOnScreen() &&
        (previous->layout != GetConfiguredCandidateWindowLayout() ||
         previous->fit_content != GetConfiguredCandidateWindowFitContent() ||
         previous->japanese_candidate_style != GetConfiguredJapanesePreeditStyle(true) ||
         previous->single_line != GetConfiguredCandidateWindowSingleLine() ||
         previous->fixed_width != GetConfiguredCandidateWindowFixedWidth() ||
         previous->fixed_width_ratio != GetConfiguredCandidateWindowFixedWidthRatio() ||
         previous->fixed_height != GetConfiguredCandidateWindowFixedHeight() ||
         previous->fixed_height_ratio != GetConfiguredCandidateWindowFixedHeightRatio() ||
         previous->candidate_skin != GetConfiguredCandidateSkin() || previous->theme_mode != GetConfiguredThemeMode() ||
         previous->theme_cand != GetConfiguredThemeCand() || previous->font != GetConfiguredCandidateFont() ||
         previous->japanese_font != GetConfiguredCandidateJapaneseFont() ||
         previous->font_size != GetConfiguredCandidateFontSize() ||
         previous->preedit_font_size != GetConfiguredCandidateWindowPreeditFontSize() ||
         previous->translation_font != GetConfiguredCandidateTranslationFont() ||
         previous->translation_font_size != GetConfiguredCandidateTranslationFontSize() ||
         previous->cand_text_color != GetConfiguredCandidateTextColor() ||
         previous->first_color != GetConfiguredFirstCandidateTextColor() ||
         previous->first_background != GetConfiguredFirstCandidateBackground()))
    {
        if (CandidatePresenter::Instance().IsBound())
        {
            ShowCandidateFrame(GetCandidateLayoutCaret());
        }
    }
    if (previous->floating_toolbar != GetConfiguredFloatingToolbarEnabled())
    {
        RestartFloatingToolbarAutoHide(L"config-sync");
        SyncMenuFloatingToolbarToggle();
    }
    else if (previous->floating_toolbar_auto_hide != GetConfiguredFloatingToolbarAutoHide() ||
             previous->floating_toolbar_auto_hide_delay != GetConfiguredFloatingToolbarAutoHideDelay())
    {
        RestartFloatingToolbarAutoHide(L"config-sync-auto-hide");
    }
    if (previous->floating_toolbar_edge_hide != GetConfiguredFloatingToolbarEdgeHide())
    {
        RefreshFloatingToolbarDock(L"config-sync-edge-hide");
    }
    if (previous->caret_state_indicator != GetConfiguredCaretStateIndicatorEnabled() &&
        !GetConfiguredCaretStateIndicatorEnabled() && ::host_windows.caret_state)
    {
        PostMessage(::host_windows.caret_state, WM_HIDE_CARET_STATE, 0, 0);
    }
    if (!FloatingToolbarItemsEqual(previous->floating_toolbar_items, GetConfiguredFloatingToolbarItems()))
    {
        ApplyConfiguredFloatingToolbarItems();
    }
    else if (std::fabs(previous->floating_toolbar_scale - GetConfiguredFloatingToolbarScale()) > 0.001 ||
             previous->floating_toolbar_font_size != GetConfiguredFloatingToolbarFontSize() ||
             previous->floating_toolbar_shadow != GetConfiguredFloatingToolbarShadow())
    {
        ApplyConfiguredFloatingToolbarSize();
    }
    if (previous->cloud_candidates && !GetConfiguredCloudCandidatesEnabled())
        FanyNamedPipe::CancelCloudCandidateRequest();
    if (previous->comma_period != GetConfiguredPagingCommaPeriodEnabled() ||
        previous->paging_worker_payload != FormatPagingCommaPeriodWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingCommaPeriodChanged,
                                               FormatPagingCommaPeriodWorkerPayload());
    }
    if (previous->smart_punctuation != GetConfiguredSmartPunctuationEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationChanged,
                                               GetConfiguredSmartPunctuationEnabled() ? L"1" : L"0");
    }
    if (previous->smart_punctuation_space_convert != GetConfiguredSmartPunctuationSpaceConvertEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationSpaceConvertChanged,
            GetConfiguredSmartPunctuationSpaceConvertEnabled() ? L"1" : L"0");
    }
    if (previous->smart_punctuation_direct_digit != GetConfiguredSmartPunctuationDirectDigitEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectDigitChanged,
            GetConfiguredSmartPunctuationDirectDigitEnabled() ? L"1" : L"0");
    }
    if (previous->smart_punctuation_direct_letter != GetConfiguredSmartPunctuationDirectLetterEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectLetterChanged,
            GetConfiguredSmartPunctuationDirectLetterEnabled() ? L"1" : L"0");
    }
    if (previous->smart_punctuation_repeat_to_chinese != GetConfiguredSmartPunctuationRepeatToChineseEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationRepeatToChineseChanged,
            GetConfiguredSmartPunctuationRepeatToChineseEnabled() ? L"1" : L"0");
    }
    if (previous->paired_punctuation != GetConfiguredPairedPunctuationEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PairedPunctuationChanged,
                                               GetConfiguredPairedPunctuationEnabled() ? L"1" : L"0");
    }
    if (previous->fullwidth_follows_language != FormatFullwidthFollowsLanguageWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::FullwidthFollowsLanguageChanged,
            FormatFullwidthFollowsLanguageWorkerPayload());
    }
    if (previous->discard_spelling_on_blur != GetConfiguredDiscardSpellingOnBlurEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::DiscardSpellingOnBlurChanged,
            GetConfiguredDiscardSpellingOnBlurEnabled() ? L"1" : L"0");
    }
    if (previous->enumeration_comma != FormatEnumerationCommaWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::EnumerationCommaKeysChanged,
            FormatEnumerationCommaWorkerPayload());
    }
    // 开关和候选窗布局任一变化都可能改变生效状态。
    if (previous->horizontal_arrow_selection != FormatHorizontalArrowSelectionWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::HorizontalArrowSelectionChanged,
            FormatHorizontalArrowSelectionWorkerPayload());
    }
    if (previous->punctuation_lock != GetConfiguredPunctuationLock())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PunctuationLockChanged,
                                               FormatPunctuationLockWorkerPayload());
        const std::string &punctuation_lock = GetConfiguredPunctuationLock();
        if (punctuation_lock == "chinese")
        {
            UpdateFtbPuncState(1);
        }
        else if (punctuation_lock == "english")
        {
            UpdateFtbPuncState(0);
        }
    }
    if (previous->tsf_diagnostic_log != GetConfiguredTsfDiagnosticLogEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::TsfDiagnosticLogChanged,
                                               GetConfiguredTsfDiagnosticLogEnabled() ? L"1" : L"0");
    }
    if (previous->statistics_enabled != GetConfiguredStatisticsEnabled())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::StatisticsEnabledChanged,
                                               GetConfiguredStatisticsEnabled() ? L"1" : L"0");
    }
    if (previous->ai_assistant_enabled != GetConfiguredAiAssistant().enabled)
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::AiContextUploadChanged,
                                               GetConfiguredAiAssistant().enabled ? L"1" : L"0");
    }
    if (previous->mid_sentence_helpcode != FormatMidSentenceHelpcodeWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged,
            FormatMidSentenceHelpcodeWorkerPayload());
    }
    if (previous->mid_sentence_helpcode_semicolon != FormatMidSentenceHelpcodeSemicolonWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged,
            FormatMidSentenceHelpcodeSemicolonWorkerPayload());
    }
    if (previous->direct_helpcode != FormatDirectHelpcodeWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged,
                                               FormatDirectHelpcodeWorkerPayload());
    }
    if (previous->direct_helpcode_end_trigger != FormatDirectHelpcodeEndTriggerWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged,
            FormatDirectHelpcodeEndTriggerWorkerPayload());
    }
    if (previous->paging_helpcode != FormatPagingHelpcodeWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged,
            FormatPagingHelpcodeWorkerPayload());
    }
    if (previous->v_mode != FormatVModeWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged,
                                               FormatVModeWorkerPayload());
    }
    if (previous->date_time_mode != FormatDateTimeModeWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::DateTimeModeChanged,
                                               FormatDateTimeModeWorkerPayload());
    }
    if (previous->chinese_ascii_spacing != FormatChineseAsciiSpacingWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged,
            FormatChineseAsciiSpacingWorkerPayload());
    }
    if (previous->candidate_select_keys != FormatCandidateSelectKeysWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged,
            FormatCandidateSelectKeysWorkerPayload());
    }
    if (previous->mid_sentence_helpcode_uppercase != FormatMidSentenceHelpcodeUppercaseWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged,
            FormatMidSentenceHelpcodeUppercaseWorkerPayload());
    }
    if (previous->end_helpcode_triggers != FormatEndHelpcodeTriggersWorkerPayload())
    {
        BroadcastToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged,
            FormatEndHelpcodeTriggersWorkerPayload());
    }
    const VoiceInputConfig &voice_input = GetConfiguredVoiceInput();
    if (previous->voice_input.enabled != voice_input.enabled ||
        previous->voice_input.hotkey_ralt != voice_input.hotkey_ralt ||
        previous->voice_input.hotkey_ctrl_f9 != voice_input.hotkey_ctrl_f9 ||
        previous->voice_input.hotkey_ctrl_win != voice_input.hotkey_ctrl_win ||
        previous->voice_input.hotkey_rctrl_ralt != voice_input.hotkey_rctrl_ralt ||
        previous->voice_input.custom_hotkey_hold != voice_input.custom_hotkey_hold ||
        previous->voice_input.custom_hotkey_toggle != voice_input.custom_hotkey_toggle)
    {
        VoiceInput::RefreshKeyboardHook();
    }
}

} // namespace

LRESULT CALLBACK WndProcCandWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_POWERBROADCAST || message == WM_DISPLAYCHANGE || message == WM_DWMCOMPOSITIONCHANGED ||
        message == WM_SETTINGCHANGE)
    {
        CAND_DIAG_LOGF(L"system window event message={:#x} wparam={:#x} lparam={:#x} {}", message,
                       static_cast<unsigned long long>(wParam), static_cast<unsigned long long>(lParam),
                       DescribeCandidateHostState());
    }

    if (IsSystemLightDarkToggle(message, lParam))
    {
        // A visible candidate window must flip immediately; a hidden one
        // re-resolves its theme on the next ShowFromGlobalState via the
        // ApplySkin fingerprint.
        if (FanyNamedPipe::IsCandidateWindowOnScreen() && CandidatePresenter::Instance().IsBound())
        {
            ShowCandidateFrame(GetCandidateLayoutCaret());
        }
    }

    if (message == WM_IMEACTIVATE)
    {
        SetImeActive(true);
        ApplyConfiguredFloatingToolbarVisibility(L"wm-imeactivate");
        return 0;
    }

    if (message == WM_IMEDEACTIVATE)
    {
        SetImeActive(false);
        ApplyConfiguredFloatingToolbarVisibility(L"wm-imedeactivate");
        return 0;
    }

    if (message == WM_SHOW_MAIN_WINDOW)
    {
        g_candidate_show_msg_pending.store(false);
        // A show arriving while a hide is still inside its grace window means the
        // hide belonged to an earlier keystroke of the same burst. Drop it, so the
        // window stays up and the user never sees the blink.
        if (g_candidate_hide_pending)
        {
            KillTimer(hwnd, TIMER_ID_CANDIDATE_HIDE_GRACE);
            g_candidate_hide_pending = false;
            g_first_key_placement.EndComposition();
            CAND_DIAG_LOGF(L"hide cancelled by show within grace");
        }
        // This handler always renders the newest published state, never a payload
        // captured when the message was posted, so an older queued show can only
        // repaint what the newer one is about to repaint. Under load the worker
        // drains a backlog and posts several at once; painting every one of them
        // is what turns a queue stall into visible strobing.
        MSG supersedingShow{};
        if (PeekMessage(&supersedingShow, hwnd, WM_SHOW_MAIN_WINDOW, WM_SHOW_MAIN_WINDOW, PM_NOREMOVE))
        {
            CAND_DIAG_LOGF(L"candidate-frame path=superseded");
            return 0;
        }
        // Checked here rather than when the show is requested: a game can enter exclusive fullscreen
        // after the IME activated, and a single frame over it is enough to throw it out of the mode.
        // Hiding also clears the rendered-visible flag, so digit/space selection does not wait for a
        // paint that will never come.
        if (IsForegroundD3DExclusiveFullscreen())
        {
            CAND_DIAG_LOGF(L"candidate-frame path=exclusive-fullscreen shown={}",
                           FanyNamedPipe::IsCandidateWindowOnScreen());
            if (FanyNamedPipe::IsCandidateWindowOnScreen())
            {
                return WndProcCandWindow(hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
            }
            FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Hidden);
            return 0;
        }
        const ULONGLONG updateStartedTick = GetTickCount64();
        // The worker does not wait for this posted message before rebuilding its candidate state, so render the page it
        // published rather than the live one.
        const Global::CandidatePageSnapshotPtr candidatePage = Global::LoadCandidatePageSnapshot();
        const auto composition = Global::published_composition.Load();
        const typing::PreeditSettings preeditSettings = ConfiguredPreeditSettings();
        const POINT reportedCaret = Global::caret_anchor.Load();
        CAND_DIAG_LOGF(L"candidate-frame show tick={} preedit_units={} payload_units={} "
                       L"caret=({},{}) follow_cursor={} anchor_valid={} {}",
                       updateStartedTick,
                       GetConfiguredCandidateWindowPreeditStyle() == "empty"
                           ? 0
                           : typing::FormatPreedit(*composition, preeditSettings).size(),
                       candidatePage->candidate_string.size(), reportedCaret.x, reportedCaret.y,
                       GetConfiguredCandidateWindowFollowCursor(), g_candidate_placement.session_anchor_valid,
                       DescribeCandidateHostState());
        EnsureSmallWindowsTopmost(L"show-candidate");
        const POINT layoutCaret = GetCandidateLayoutCaret();
        ArmCaretFallback(hwnd);
        const bool showPreedit = GetConfiguredCandidateWindowPreeditStyle() != "empty";
        japanese::PreeditRange confirmed;
        const std::wstring preedit = typing::FormatPreedit(*composition, preeditSettings, &confirmed);
        g_first_key_placement.NoteShow(preedit);
        // Suppress a repaint that would reproduce the frame already on screen.
        // g_candidate_force_layout marks the cases (DPI / display change) where
        // the same content must still be re-laid out, so never dedup through it.
        std::wstring signaturePreedit = showPreedit ? preedit : std::wstring{};
        if (showPreedit && confirmed.length)
            signaturePreedit += L'\t' + std::to_wstring(confirmed.start) + L',' + std::to_wstring(confirmed.length);
        const CandidateFramePageState pageState{candidatePage->selected_index_in_page, candidatePage->page_index,
                                                candidatePage->has_previous_page, candidatePage->has_next_page};
        const std::wstring frameSignature = CandidateFrameSignature(signaturePreedit, candidatePage->page_views,
                                                                    layoutCaret.x, layoutCaret.y, pageState);
        if (FanyNamedPipe::IsCandidateWindowOnScreen() && !g_candidate_force_layout.load() &&
            frameSignature == g_last_rendered_candidate_signature &&
            updateStartedTick - g_last_rendered_candidate_tick < kCandidateShowDedupWindowMs)
        {
            // The frame already on screen is identical to the page just loaded, so the render echo is
            // honest even though nothing was repainted. Without it a digit/space selection would wait
            // out the full timeout on content that is already visible.
            FanyNamedPipe::NoteCandidatePagePainted(candidatePage->generation,
                                                    CandidatePresenter::Instance().LastShownCount());
            CAND_DIAG_LOGF(L"candidate-frame path=dedup page_gen={}", candidatePage->generation);
            return 0;
        }
        g_last_rendered_candidate_signature = frameSignature;
        g_last_rendered_candidate_tick = updateStartedTick;
        if (CandidatePresenter::Instance().IsBound())
        {
            const bool drawn = ShowCandidateFrame(layoutCaret);
            NotePlacedCandidateCaret(layoutCaret);
            if (drawn)
            {
                CAND_DIAG_LOGF(L"candidate-frame path=d2d elapsed_ms={} since_show_request_ms={}",
                               GetTickCount64() - updateStartedTick,
                               GetTickCount64() - g_candidate_show_posted_tick.load());
            }
        }
        return 0;
    }

    if (message == WM_HIDE_MAIN_WINDOW || (message == WM_TIMER && wParam == TIMER_ID_CANDIDATE_HIDE_GRACE))
    {
        // 排着的绘制重试也是一次显示请求，不能让它取消掉下面这个还在宽限里的隐藏。
        CandidatePresenter::Instance().CancelPresentRetry();
        // wParam != 0 marks a hide the worker delivered late, i.e. one that may
        // already be superseded by keystrokes queued behind it. Only those get the
        // grace; a hide arriving on time is a real commit or focus loss and is
        // applied straight away so typing keeps its snap.
        if (message == WM_HIDE_MAIN_WINDOW && wParam != 0)
        {
            // Repeat hides while one is already armed need no extra work — that is
            // where the redundant back-to-back hides get absorbed.
            if (!g_candidate_hide_pending)
            {
                g_candidate_hide_pending = true;
                SetTimer(hwnd, TIMER_ID_CANDIDATE_HIDE_GRACE, kCandidateHideGraceMs, nullptr);
            }
            CAND_DIAG_LOGF(L"hide message deferred grace_ms={} {}", kCandidateHideGraceMs,
                           DescribeCandidateHostState());
            return 0;
        }
        KillTimer(hwnd, TIMER_ID_CANDIDATE_HIDE_GRACE);
        g_candidate_hide_pending = false;
        CAND_DIAG_LOGF(L"hide message begin {}", DescribeCandidateHostState());
        FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Hidden);
        g_last_rendered_candidate_signature.clear();
        g_first_key_placement.EndComposition();
        KillTimer(hwnd, TIMER_ID_CANDIDATE_MOVE_SETTLE);
        g_candidate_placement.session_anchor_valid = false;
        ResetCaretFallback(hwnd);
        ResetCandidatePlacementMemory();
        {
            SuppressCandidateDpiChange suppressDpi;
            if (CandidatePresenter::Instance().IsBound())
            {
                CandidatePresenter::Instance().Hide();
            }
            else
            {
                SetHostWindowCloaked(hwnd, true);
            }
        }
        CAND_DIAG_LOGF(L"hide message end {}", DescribeCandidateHostState());
        return 0;
    }

    if (message == WM_MOVE_CANDIDATE_WINDOW)
    {
        g_candidate_move_msg_pending.store(false);
        const POINT reported = Global::caret_anchor.Load();
        CAND_DIAG_LOGF(L"move message caret=({},{}) {}", reported.x, reported.y, DescribeCandidateHostState());
        if (!FanyNamedPipe::IsCandidateWindowOnScreen())
        {
            return 0;
        }
        const bool forceLayout = g_candidate_force_layout.exchange(false);
        const POINT layoutCaret = GetCandidateLayoutCaret();
        ArmCaretFallback(hwnd);
        const bool sameCaret =
            g_candidate_placement.last_caret_x == layoutCaret.x && g_candidate_placement.last_caret_y == layoutCaret.y;
        // Position locking applies only after the first usable anchor has been
        // placed. A deferred show still needs its first valid MoveCandidate, and
        // so does a card that is only standing on the fallback anchor.
        const bool awaitingInitialPlacement =
            g_candidate_placement.last_caret_y == Global::INVALID_Y || g_caret_fallback_placed;
        if (!forceLayout && !GetConfiguredCandidateWindowFollowCursor() && !awaitingInitialPlacement)
        {
            CAND_DIAG_LOGF(L"candidate-position move-ignored locked_anchor=({},{}) reported=({},{})", layoutCaret.x,
                           layoutCaret.y, Global::caret_anchor.Load().x, Global::caret_anchor.Load().y);
            return 0;
        }
        if (!forceLayout && !sameCaret && !CandidateCaretNeedsStableFollow(hwnd, layoutCaret))
        {
            CAND_DIAG_LOGF(L"candidate-position same-line-follow-suppressed anchor=({},{}) reported=({},{})",
                           g_candidate_placement.last_caret_x, g_candidate_placement.last_caret_y, layoutCaret.x,
                           layoutCaret.y);
            return 0;
        }
        if (!forceLayout && sameCaret && IsCandidateHostPaintedVisible(hwnd))
        {
            CAND_DIAG_LOGF(L"move skipped same caret visible=true");
            return 0;
        }
        if (forceLayout)
        {
            KillTimer(hwnd, TIMER_ID_CANDIDATE_MOVE_SETTLE);
            FineTuneWindow(hwnd);
            return 0;
        }
        // Some hosts animate the composition rectangle and report a new caret
        // every few milliseconds. Lay out only the latest settled anchor.
        KillTimer(hwnd, TIMER_ID_CANDIDATE_MOVE_SETTLE);
        SetTimer(hwnd, TIMER_ID_CANDIDATE_MOVE_SETTLE, kCandidateMoveSettleMs, nullptr);
        return 0;
    }

    if (message == WM_DPICHANGED)
    {
        // Never apply the suggested rect or re-layout while we are inside our own
        // SetWindowPos: that path is what delivers this message synchronously on
        // focus-switch hide, and re-entering stalls the server UI thread.
        if (g_candidate_placement.dpi_change_suppress_count > 0)
        {
            return 0;
        }

        // Visible candidate: defer the re-layout via the move message so it never
        // nests inside this handler.
        if (FanyNamedPipe::IsCandidateWindowOnScreen() && Global::caret_anchor.Load().y != Global::INVALID_Y)
        {
            g_candidate_force_layout.store(true);
            PostMessage(hwnd, WM_MOVE_CANDIDATE_WINDOW, 0, 0);
        }
        // Hidden: keep the current host size. DefWindowProc must not run —
        // returning 0 without SetWindowPos is intentional.
        return 0;
    }

    if (message == WM_IMESWITCH)
    {
        const int cn = wParam != 0 ? 1 : 0;
        const std::string &punctuation_lock = GetConfiguredPunctuationLock();
        const int punc = punctuation_lock == "chinese" ? 1 : punctuation_lock == "english" ? 0 : cn;
        UpdateFtbCnEnAndPuncState(cn, punc);
        return 0;
    }

    if (message == WM_PUNCSWITCH)
    {
        if (wParam == 0) // 此时是中文标点状态
        {
            /* 更新 floating toolbar 的标点全角和半角状态为全角 */
            UpdateFtbPuncState(0);
        }
        else // 此时是英文标点状态
        {
            /* 更新 floating toolbar 的标点全角和半角状态为半角 */
            UpdateFtbPuncState(1);
        }
        return 0;
    }

    if (message == WM_DOUBLESINGLEBYTESWITCH)
    {
        if (wParam == 0) // 此时是半角状态
        {
            /* 更新 floating toolbar 的全角和半角状态为半角 */
            UpdateFtbDoubleSingleByteState(0);
        }
        else // 此时是全角状态
        {
            /* 更新 floating toolbar 的全角和半角状态为全角 */
            UpdateFtbDoubleSingleByteState(1);
        }
        return 0;
    }

    if (message == WM_REFRESH_CHARACTER_SET)
    {
        UpdateFtbCharacterSetState();
        FloatingToolbarPresenter::Instance().ApplyTheme();
        FanyNamedPipe::EnqueueRefreshCandidatePageTask();
        return 0;
    }

    if (message == WM_APPLY_IME_CONFIG)
    {
        if (wParam != 0)
        {
            ForceReloadConfiguredCandidateSkin();
            if (FanyNamedPipe::IsCandidateWindowOnScreen() && CandidatePresenter::Instance().IsBound())
            {
                ShowCandidateFrame(GetCandidateLayoutCaret());
            }
            return 0;
        }
        InvalidateImeConfigWriteTime();
        PostMessage(hwnd, WM_TIMER, TIMER_ID_CONFIG_SYNC, 0);
        return 0;
    }

    if (message == WM_APPLY_IME_INPUT_SCHEME)
    {
        InvalidateImeConfigWriteTime();
        SyncConfiguredState(hwnd, true);
        return 0;
    }

    if (WM_CANDIDATE_CARET_FALLBACK != 0 && message == WM_CANDIDATE_CARET_FALLBACK)
    {
        CaretFallback::Result result;
        if (static_cast<uint32_t>(wParam) != g_caret_fallback_generation ||
            !CaretFallback::TakeResult(g_caret_fallback_generation, &result))
        {
            CAND_DIAG_LOGF(L"caret-fallback stale result generation={} current={}", static_cast<uint32_t>(wParam),
                           g_caret_fallback_generation);
            return 0;
        }
        CAND_DIAG_LOGF(L"caret-fallback result source={} anchor=({},{}) elapsed_ms={} attempt={} tsf=({},{}) trace:{}",
                       CaretFallback::SourceName(result.source), result.anchor.x, result.anchor.y, result.elapsedMs,
                       g_caret_fallback_attempts, Global::caret_anchor.Load().x, Global::caret_anchor.Load().y,
                       result.trace);
        if (result.source == CaretFallback::Source::None)
        {
            // Let a later keystroke try again, up to the per-composition cap;
            // meanwhile show the card in the screen corner rather than not at all.
            g_caret_fallback_armed = false;
            PinCandidateToScreenCorner(hwnd);
            return 0;
        }
        if (!FanyNamedPipe::IsCandidateWindowOnScreen() || Global::caret_anchor.Load().y != Global::INVALID_Y)
        {
            return 0;
        }
        UnpinCaretFallback();
        g_caret_fallback_valid = true;
        g_caret_fallback_anchor = result.anchor;
        FineTuneWindow(hwnd);
        return 0;
    }

    if (message == WM_TOGGLE_CANDIDATE_EXPAND && CandidatePresenter::Instance().IsBound())
    {
        if (CandidatePresenter::Instance().ToggleExpanded())
        {
            ShowCandidateFrame(Global::caret_anchor.Load());
        }
        return 0;
    }

    if (CandidatePresenter::Instance().HandleMessage(message, wParam, lParam))
    {
        return message == WM_ERASEBKGND ? 1 : 0;
    }

    switch (message)
    {
    case WM_TIMER: {
        if (wParam == TIMER_ID_CANDIDATE_CARET_FALLBACK)
        {
            KillTimer(hwnd, TIMER_ID_CANDIDATE_CARET_FALLBACK);
            if (!FanyNamedPipe::IsCandidateWindowOnScreen() || Global::caret_anchor.Load().y != Global::INVALID_Y)
            {
                // TSF delivered an anchor in time; a later unresolved one may arm again.
                g_caret_fallback_armed = false;
                break;
            }
            const DWORD clientProcessId = static_cast<DWORD>(GetActivePipeClient().client_id >> 32);
            if (clientProcessId == 0)
            {
                CAND_DIAG_LOGF(L"caret-fallback skipped: no active client");
                PinCandidateToScreenCorner(hwnd);
                break;
            }
            ++g_caret_fallback_attempts;
            CAND_DIAG_LOGF(L"caret-fallback request generation={} attempt={} client_pid={}",
                           g_caret_fallback_generation, g_caret_fallback_attempts, clientProcessId);
            CaretFallback::Request(hwnd, WM_CANDIDATE_CARET_FALLBACK, g_caret_fallback_generation, clientProcessId);
            break;
        }
        if (wParam == TIMER_ID_CANDIDATE_MOVE_SETTLE)
        {
            KillTimer(hwnd, TIMER_ID_CANDIDATE_MOVE_SETTLE);
            if (!FanyNamedPipe::IsCandidateWindowOnScreen())
            {
                break;
            }
            const POINT layoutCaret = GetCandidateLayoutCaret();
            const bool sameCaret = g_candidate_placement.last_caret_x == layoutCaret.x &&
                                   g_candidate_placement.last_caret_y == layoutCaret.y;
            if (!sameCaret && CandidateCaretNeedsStableFollow(hwnd, layoutCaret))
            {
                CAND_DIAG_LOGF(L"candidate-layout settled-move last=({},{}) caret=({},{})",
                               g_candidate_placement.last_caret_x, g_candidate_placement.last_caret_y, layoutCaret.x,
                               layoutCaret.y);
                FineTuneWindow(hwnd);
            }
            break;
        }
        if (wParam == TIMER_ID_CONFIG_SYNC)
        {
            SyncConfiguredState(hwnd, false);
            FanyNamedPipe::EnqueueEnsureInputSessionMatchesConfigTask();
        }
        break;
    }

    case WM_MOUSEACTIVATE:
        // Stop the window from being activated by mouse click
        return MA_NOACTIVATE;

    case WM_ACTIVATE: {
        if (LOWORD(wParam) != WA_INACTIVE)
        {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        }
        break;
    }

    /* Clear dictionary buffer cache */
    case WM_CLS_DICT_CACHE: {
        FanyNamedPipe::EnqueueResetInputSessionCacheTask();
#ifdef FANY_DEBUG
        (void)0;
#endif
        break;
    }

    case WM_COMMIT_CANDIDATE: {
        int one_based = static_cast<int>(wParam);
#ifdef FANY_DEBUG
        (void)0;
#endif
        FanyNamedPipe::EnqueueCandidateUiAction(FanyNamedPipe::CandidateUiAction::Commit, one_based);

        break;
    }

    case WM_PIN_TO_TOP_CANDIDATE: {
        int one_based = static_cast<int>(wParam);
#ifdef FANY_DEBUG
        (void)0;
#endif
        FanyNamedPipe::EnqueueCandidateUiAction(FanyNamedPipe::CandidateUiAction::Pin, one_based, 0,
                                                static_cast<std::uint64_t>(lParam));

        break;
    }

    case WM_DELETE_CANDIDATE: {
        int one_based = static_cast<int>(wParam);
#ifdef FANY_DEBUG
        (void)0;
#endif
        FanyNamedPipe::EnqueueCandidateUiAction(FanyNamedPipe::CandidateUiAction::Delete, one_based, 0,
                                                static_cast<std::uint64_t>(lParam));

        break;
    }
    case WM_FIX_CANDIDATE_POSITION:
        FanyNamedPipe::EnqueueCandidateUiAction(FanyNamedPipe::CandidateUiAction::FixPosition,
                                                static_cast<int>(LOWORD(wParam)), static_cast<int>(HIWORD(wParam)),
                                                static_cast<std::uint64_t>(lParam));
        break;
    case WM_CLEAR_CANDIDATE_POSITION:
        FanyNamedPipe::EnqueueCandidateUiAction(FanyNamedPipe::CandidateUiAction::ClearPosition,
                                                static_cast<int>(wParam), 0, static_cast<std::uint64_t>(lParam));
        break;

    case WM_PAGE_CANDIDATE:
        // The presenter funnels wheel paging through here, so this is the one
        // place the setting has to be honoured.
        if (!GetConfiguredPagingMouseWheelEnabled())
        {
            break;
        }
        FanyNamedPipe::EnqueueCandidateUiPaging(wParam == CANDIDATE_PAGE_NEXT
                                                    ? FanyNamedPipe::CandidateUiAction::PageDown
                                                    : FanyNamedPipe::CandidateUiAction::PageUp,
                                                static_cast<int>(lParam));
        break;

    case WM_PAGE_CANDIDATE_ARROW:
        // 翻页箭头是皮肤显式放出来的按钮，点了就翻，与滚轮开关无关。
        FanyNamedPipe::EnqueueCandidateUiPaging(wParam == CANDIDATE_PAGE_NEXT
                                                    ? FanyNamedPipe::CandidateUiAction::PageDown
                                                    : FanyNamedPipe::CandidateUiAction::PageUp,
                                                static_cast<int>(lParam));
        break;

    case WM_COMMIT_CANDIDATE_AT: {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring *>(lParam));
        if (text)
        {
            FanyNamedPipe::EnqueueCandidateUiCommitAt(static_cast<int>(wParam), std::move(*text));
        }
        break;
    }

    case WM_EXPAND_CANDIDATES:
        FanyNamedPipe::EnqueueCandidateUiExpand();
        break;

    case WM_DR_DICT_LOOKUP: {
        // DR Dict 查词快捷键：候选窗照常隐藏，弹窗开在候选窗本该在的光标处，拿不到光标才退回鼠标位置。
        std::unique_ptr<std::wstring> word(reinterpret_cast<std::wstring *>(lParam));
        if (!word)
        {
            break;
        }
        // 先读锚点：隐藏会清掉会话锚点和 UIA 兜底光标。
        const std::optional<RECT> caret = DictionaryLookupCaret();
        if (FanyNamedPipe::IsCandidateWindowOnScreen())
        {
            WndProcCandWindow(hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
        }
        DrDictLookup::LookupFromKeyboard(std::move(*word), caret);
        break;
    }

    case WM_CLEAR_IME_ENGINE_CACHE: {
#ifdef FANY_DEBUG
        (void)0;
#endif
        /* 清除候选词缓存 */
        FanyNamedPipe::EnqueueResetInputSessionCacheTask();
        break;
    }

    case WM_DESTROY: {
        PostQuitMessage(0);
        break;
    }
    default:
        return DefWindowProc(hwnd, message, wParam, lParam);
    }

    return 0;
}

#include "event_listener.h"
#include "engine/contracts/temporary_japanese_input.h"
#include "engine/contracts/japanese_bracket_candidates.h"
#include <Windows.h>
#include <debugapi.h>
#include <ioapiset.h>
#include <string>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <utility>
#include <unordered_map>
#include "Ipc.h"
#include "ipc/ai_context_policy.h"
#include "typing/input_history.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "ipc/async_request_origin.h"
#include "ipc/candidate_state_reply.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/status_caps_lock_policy.h"
#include "window/window_hook.h"
#include "defines/defines.h"
#include "ipc.h"
#include "defines/globals.h"
#include "utils/common_utils.h"
#include <boost/range/iterator_range_core.hpp>
#include <boost/range/iterator_range.hpp>
#include <boost/algorithm/string/join.hpp>
#include <boost/algorithm/string.hpp>
#include "global/globals.h"
#include "ipc/event_listener.h"
#include "window/caret_state_indicator.h"
#include "window/caret_state_indicator_policy.h"
#include "utils/ime_utils.h"
#include "typing/published_composition.h"
#include "cloud/cloud_ime.h"
#include "cloud/cloud_translation.h"
#include "ai/ai_assistant.h"
#include "english/english_ime.h"
#include "config/ime_config.h"
#include "engine/contracts/long_commit_text.h"
#include "engine/contracts/uiless_page.h"
#include "engine/contracts/v_mode_input.h"
#include "engine/contracts/zhuyin_key_policy.h"
#include "conversion/chinese_converter.h"
#include "conversion/traditional_spelling_index.h"
#include "log/candidate_diag_log.h"
#include "ipc/event_listener_internal.h"
#include "ipc/candidate_render_sync.h"
#include "ai/jev_candidate_policy.h"

using namespace event_listener_detail;

namespace event_listener_detail
{
} // namespace event_listener_detail

namespace
{
// Sticky UILess for the active Main-pipe client. When set, never raise the
// candidate HWND — hosts (games) draw via ITfUIElementSink instead.
} // namespace

namespace event_listener_detail
{
std::string TranslationTargetLanguage(EnglishIme::TranslationDirection direction)
{
    return direction == EnglishIme::TranslationDirection::EnglishToChinese
               ? GetConfiguredTranslation()->english_target_language
               : GetConfiguredTencentTmt().target_language;
}

std::string TranslationIdentity(const EnglishIme::TranslationQuery &query)
{
    return typing::TranslationIdentity(query, TranslationTargetLanguage(query.direction));
}

bool CandidateTranslationsEnabledFor(EnglishIme::TranslationDirection direction)
{
    return direction == EnglishIme::TranslationDirection::EnglishToChinese
               ? GetConfiguredEnglishCandidateTranslationsEnabled()
               : GetConfiguredCandidateTranslationsEnabled();
}

bool AnyCandidateTranslationsEnabled()
{
    return GetConfiguredCandidateTranslationsEnabled() || GetConfiguredEnglishCandidateTranslationsEnabled();
}

bool IsCandidateSubPageActive()
{
    return typing::Session().candidate_list().SubPageActive();
}

bool CanMergeAsyncCandidates()
{
    return !IsCandidateSubPageActive() && !typing::Session().candidate_list().ui.selection_started;
}

bool IsUiLessMode()
{
    return typing::Session().ui_less();
}

void ApplyUiLessFromPacket(const FanyImeNamedpipeData &pipe_data)
{
    const bool wasUiLess = IsUiLessMode();
    typing::Session().ApplyUiLessEvent(pipe_data.event_type, pipe_data.keycode, pipe_data.modifiers_down);

    if (!wasUiLess && IsUiLessMode())
    {
        typing::Session().annotations().CancelTranslationRequest();
        typing::Session().annotations().ClearGlosses();
        SessionOutlets().async.ClearTranslations();
        // A prior non-UILess session may have left the candidate HWND visible;
        // hide it immediately when the host takes over drawing.
        WithdrawCandidateWindow();
        // Same for a caret badge shown just before the host went UILess.
        if (const HWND caretState = SessionOutlets().window.CaretStateWindow())
        {
            SessionOutlets().window.PostWindowMessage(caretState, WM_HIDE_CARET_STATE, 0, 0);
        }
    }
}

} // namespace event_listener_detail

namespace
{
class CandidatePageSurface : public FanyImeIpc::CandidatePages::SurfacePort
{
  public:
    void publish(const FanyImeIpc::CandidatePage &page) override
    {
        if (!page.snapshot)
            return;
        PublishComposition();
        Global::PublishCandidatePageSnapshot(page.snapshot);
        SessionOutlets().reply.WriteDataToSharedMemory(page.snapshot->candidate_string, true);
    }

    void request_show() override
    {
        PublishComposition();
        if (IsUiLessMode() || !SessionOutlets().window.CandidateWindow())
        {
            CAND_DIAG_LOGF(L"show request skipped uiless={} hwnd_present={}", IsUiLessMode(),
                           SessionOutlets().window.CandidateWindow() != nullptr);
            return;
        }
        if (typing::Session().late_results().ShouldHoldShow(typing::Session().composition().creating_word.active,
                                                            IsCandidateSubPageActive()))
        {
            CAND_DIAG_LOGF(L"show request deferred to english query raw_units={}",
                           typing::Session().composition().raw_input_with_cases.size());
            return;
        }
        bool expected = false;
        if (!g_candidate_show_msg_pending.compare_exchange_strong(expected, true))
        {
            CAND_DIAG_LOGF(L"show request coalesced raw_units={} candidate_count={}",
                           typing::Session().composition().raw_input_with_cases.size(),
                           typing::Session().candidate_list().ui.items.size());
            return;
        }
        CAND_DIAG_LOGF(L"show request posted raw_units={} candidate_count={}",
                       typing::Session().composition().raw_input_with_cases.size(),
                       typing::Session().candidate_list().ui.items.size());
        g_candidate_show_posted_tick.store(GetTickCount64());
        if (!SessionOutlets().window.PostWindowMessage(SessionOutlets().window.CandidateWindow(), WM_SHOW_MAIN_WINDOW,
                                                       0, 0))
            g_candidate_show_msg_pending.store(false);
    }

    void hide() override
    {
        Global::ClearCandidatePageSnapshot();
        dismiss_window(false);
    }

    void dismiss_window(bool late) override
    {
        if (SessionOutlets().window.CandidateWindow() &&
            SessionOutlets().window.IsWindow(SessionOutlets().window.CandidateWindow()))
            SessionOutlets().window.PostWindowMessage(SessionOutlets().window.CandidateWindow(), WM_HIDE_MAIN_WINDOW,
                                                      late ? 1 : 0, 0);
    }

    bool uiless() const override
    {
        return IsUiLessMode();
    }
};

struct CandidatePagesRuntime
{
    CandidatePageSurface surface;
    FanyImeIpc::CandidatePages pages{surface,
                                     std::chrono::milliseconds{FanyImeIpc::kCandidateSelectionRenderWaitMaxMs}};
};

CandidatePagesRuntime &Pages()
{
    static CandidatePagesRuntime runtime;
    return runtime;
}
} // namespace

namespace event_listener_detail
{
void PublishComposition()
{
    Global::published_composition.Publish(typing::Session().composition().View());
}

void RequestShowCandidateWindow()
{
    ShowPublishedCandidatePage();
}

void RequestShowCandidateWindowDeferred()
{
    if (IsUiLessMode() || !SessionOutlets().window.CandidateWindow() || !typing::Session().Engine())
    {
        CAND_DIAG_LOGF(L"async show request skipped uiless={} hwnd_present={} session={}", IsUiLessMode(),
                       SessionOutlets().window.CandidateWindow() != nullptr, typing::Session().Engine() != nullptr);
        return;
    }
    if (typing::Session().late_results().ShouldHoldShow(typing::Session().composition().creating_word.active,
                                                        IsCandidateSubPageActive()))
    {
        CAND_DIAG_LOGF(L"async show request deferred to english query raw_units={}",
                       typing::Session().composition().raw_input_with_cases.size());
        return;
    }
    if (!typing::Session().Engine() || typing::Session().Engine()->get_pinyin_sequence_with_cases().empty() ||
        typing::Session().candidate_list().ui.items.empty())
    {
        CAND_DIAG_LOGF(L"async show request skipped empty");
        return;
    }
    if (!CanMergeAsyncCandidates())
    {
        CAND_DIAG_LOGF(L"async show request skipped user interaction");
        return;
    }

    const bool accepted = UpdateCurrentCandidatePage();
    CAND_DIAG_LOGF(L"async show request accepted={} raw_units={} candidate_count={}", accepted,
                   typing::Session().Engine()->get_pinyin_sequence_with_cases().size(),
                   typing::Session().candidate_list().ui.items.size());
}

void PublishCandidatePage(FanyImeIpc::CandidatePage page)
{
    Pages().pages.Publish(std::move(page));
}

void ShowCandidatePage(FanyImeIpc::CandidatePage page)
{
    Pages().pages.Show(std::move(page));
}

void UpdateCandidatePage(FanyImeIpc::CandidatePage page)
{
    (void)Pages().pages.Update(std::move(page));
}

bool UpdateCurrentCandidatePage()
{
    return Pages().pages.UpdateCurrent();
}

void ShowPublishedCandidatePage()
{
    Pages().pages.Show();
}

void HideCandidatePages()
{
    Pages().pages.Hide();
}

void DismissCandidateWindow(bool late)
{
    Pages().pages.DismissWindow(late);
}

std::optional<FanyImeIpc::CandidateChoice> CommitCandidateSlot(int index_in_page)
{
    return Pages().pages.CommitSlot(index_in_page);
}

std::optional<FanyImeIpc::CandidateChoice> CommitCandidateHighlighted()
{
    return Pages().pages.CommitHighlighted();
}

std::optional<FanyImeIpc::CandidateChoice> CommitCandidateAt(int index_in_page)
{
    return Pages().pages.CommitAt(index_in_page);
}

bool HasCandidatePage()
{
    return Pages().pages.HasPage();
}

FanyImeIpc::ActingPage ActingCandidatePage()
{
    return FanyImeIpc::ActOnSeenPage(Pages().pages, typing::Session().candidate_list().ui);
}

std::optional<WordItem> UiActionCandidate(std::uint64_t painted_generation, int one_based_index)
{
    return FanyImeIpc::UiActionTarget(Pages().pages, typing::Session().candidate_list().ui, painted_generation,
                                      one_based_index);
}

void NoteCandidatePagePainted(std::uint64_t generation, int shown_count)
{
    Pages().pages.Painted(generation, shown_count);
}

std::uint64_t PublishedCandidatePageGeneration()
{
    return Pages().pages.PublishedGeneration();
}

FanyImeIpc::PublishedPaintWait WaitForPublishedCandidatePaint()
{
    return Pages().pages.WaitForPublishedPaint();
}

void LatchCandidateUiInteraction()
{
    if (Pages().pages.TakeInteraction())
        typing::Session().candidate_list().ui.begin_selection();
}

void WithdrawCandidateWindow()
{
    Pages().pages.Withdraw();
}

// Drop every published candidate page and hide the candidate window without
// touching the composition session. The creating-word state can survive with no
// pinyin left after a segment Backspace, and that state must not be reset just
// because there is nothing left to offer as candidates.
void HideCandidateWindowAndDropItems()
{
    FanyNamedPipe::ResetRescoreRequeryBudget();
    typing::Session().candidate_list().ui.set_items({});
    typing::Session().candidate_list().ui.page_input.clear();
    typing::Session().candidate_list().ui.page_prefix_end = 0;
    HideCandidatePages();
}
} // namespace event_listener_detail

namespace event_listener_detail
{
FanyImeVModeInput::Trigger CurrentVModeTrigger()
{
    return FanyImeVModeInput::TriggerFromPayload(FormatVModeWorkerPayload().front());
}

bool IsVModeCompositionActive(const std::string &raw)
{
    return typing::Composition::VModeActive(raw, CurrentVModeTrigger());
}

bool IsSpecialModeCompositionActive(const std::string &raw)
{
    return typing::Session().composition().SpecialModeActive(raw, CurrentVModeTrigger());
}

bool IsWubiLiteralComposition(const std::string &raw)
{
    return typing::Session().composition().WubiLiteral(raw, CurrentVModeTrigger());
}
} // namespace event_listener_detail

namespace
{
std::mutex g_status_snapshot_mutex;
int g_latest_status_snapshot = -1;
bool g_latest_english_input_mode = false;
} // namespace

namespace event_listener_detail
{
// Global CN/EN authority for input.ime_mode_scope = "global".
// -1 until first StatusSnapshot or lazy seed from default_ime_mode.
int g_authoritative_cn_mode = -1;
} // namespace event_listener_detail

namespace
{
// The toolbar is global but the mode is per TSF client, so an activation would
// otherwise keep displaying the outgoing client's mode until the incoming one
// happens to send its first snapshot. Entries are dropped when the client's
// main pipe unregisters.
std::unordered_map<uint64_t, int> g_client_status_snapshots;

HWND g_status_snapshot_window = nullptr;
std::mutex g_candidate_ui_owner_mutex;
FanyImeIpc::CandidateUiOwnerState g_candidate_ui_owner;
} // namespace

namespace event_listener_detail
{
void PublishCandidateUiOwner(uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    g_candidate_ui_owner.publish(client_id, activation_epoch);
}
} // namespace event_listener_detail

namespace
{
void ClearCandidateUiOwner()
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    g_candidate_ui_owner.clear();
}
} // namespace

namespace event_listener_detail
{
FanyImeIpc::CandidateUiOwner SnapshotCandidateUiOwner()
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    return g_candidate_ui_owner.snapshot();
}

bool CandidateUiOwnerIsCurrent(const FanyImeIpc::CandidateUiOwner &owner)
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    return g_candidate_ui_owner.matches(owner);
}

void PublishStatusSnapshotValue(int packed_state)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_latest_status_snapshot = packed_state;
    const bool has_window = g_status_snapshot_window && IsWindow(g_status_snapshot_window);
    if (has_window)
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_STATUS,
                    FanyImeIpc::WithCapsLockBit(packed_state, SessionOutlets().window.GetServerCapsLockState() != 0),
                    0);
    }
}
} // namespace event_listener_detail

namespace
{
void PublishEnglishInputModeValue(bool enabled)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_latest_english_input_mode = enabled;
    const bool has_window = g_status_snapshot_window && SessionOutlets().window.IsWindow(g_status_snapshot_window);
    if (has_window)
    {
        SessionOutlets().window.PostWindowMessage(g_status_snapshot_window, UPDATE_FTB_ENGLISH_INPUT_MODE,
                                                  enabled ? 1 : 0, 0);
    }
}
} // namespace

namespace event_listener_detail
{
void SetEnglishInputMode(bool enabled)
{
    if (typing::Session().english_input_mode() == enabled)
    {
        return;
    }
    typing::Session().set_english_input_mode(enabled);
    PublishEnglishInputModeValue(enabled);
    SessionOutlets().reply.BroadcastToTsfWorkerThreadViaNamedpipe(
        FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged, FanyNamedPipe::TemporaryJapanesePolicyPayload());
}

void RememberClientStatusSnapshot(uint64_t client_id, int packed_state)
{
    if (client_id == 0)
    {
        return;
    }
    std::lock_guard lock(g_status_snapshot_mutex);
    g_client_status_snapshots[client_id] = packed_state;
}

void ForgetClientStatusSnapshot(uint64_t client_id)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_client_status_snapshots.erase(client_id);
}

// Returns -1 when this client has never reported a mode.
int RecallClientStatusSnapshot(uint64_t client_id)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    const auto it = g_client_status_snapshots.find(client_id);
    return it == g_client_status_snapshots.end() ? -1 : it->second;
}

// Caret-badge events are presentation only. They never touch the toolbar or
// the status snapshot: StatusSnapshot remains the single source of mode state.
void PostCaretStateBadge(FanyImeUi::CaretStateBadge badge, int x, int y)
{
    const HWND hwnd = SessionOutlets().window.CaretStateWindow();
    if (!hwnd || !FanyImeUi::IsUsableCaretAnchor(x, y))
        return;
    auto *request = new (std::nothrow) CaretStateIndicator::ShowRequest{std::move(badge), POINT{x, y}, IsUiLessMode()};
    if (request &&
        !SessionOutlets().window.PostWindowMessage(hwnd, WM_SHOW_CARET_STATE, 0, reinterpret_cast<LPARAM>(request)))
        delete request;
}

void UpdateCloudInput(const std::string &input, uint64_t client_id, uint64_t activation_epoch)
{
    const bool japanese =
        typing::Session().Engine() && typing::Session().Engine()->current_scheme_type() == SchemeType::JapaneseRomaji;
    std::string effective_input;
    const auto compose_while_the_switch_cannot_void_it = [&]() -> std::optional<AsyncRequestOrigin> {
        if (input.empty())
            return std::nullopt;
        AsyncRequestOrigin request{client_id, activation_epoch, 0, input};
        if (typing::Session().Engine())
            request.engine_query = typing::Session().Engine()->online_query();
        if (!GetConfiguredCloudCandidatesEnabled())
            return std::nullopt;
        effective_input = input;
        return request;
    };
    typing::Session().late_results().IssueComposedUnderLock(
        typing::Requester::Cloud, compose_while_the_switch_cannot_void_it,
        [&](uint64_t generation) { SessionOutlets().async.CloudInputChanged(effective_input, japanese, generation); });
}

void UpdateEnglishInput(const std::string &input, uint64_t client_id, uint64_t activation_epoch, bool dedicated_mode)
{
    const size_t mixed_min_prefix =
        dedicated_mode ? size_t{1} : static_cast<size_t>(GetConfiguredEnglishMixedInputMinChars());
    std::optional<AsyncRequestOrigin> request;
    if (!input.empty())
        request = AsyncRequestOrigin{client_id, activation_epoch, 0, input};
    typing::Session().late_results().Issue(typing::Requester::English, std::move(request), [&](uint64_t generation) {
        SessionOutlets().async.EnglishInputChanged(input, dedicated_mode, mixed_min_prefix, generation);
    });
}

void UpdateMixedInput(MixedCandidates::Request request, uint64_t client_id, uint64_t activation_epoch)
{
    std::optional<AsyncRequestOrigin> origin;
    if (!request.input.empty())
        origin = AsyncRequestOrigin{client_id, activation_epoch, 0, request.input};
    typing::Session().late_results().Issue(typing::Requester::Mixed, std::move(origin), [&](uint64_t generation) {
        SessionOutlets().async.MixedInputChanged(std::move(request), generation);
    });
}
} // namespace event_listener_detail

namespace
{
std::vector<std::string> SplitPinyin(const std::string &segmentation)
{
    std::vector<std::string> result;
    boost::split(result, segmentation, boost::is_any_of("' "), boost::token_compress_on);
    result.erase(std::remove_if(result.begin(), result.end(), [](const std::string &item) { return item.empty(); }),
                 result.end());
    return result;
}
} // namespace

namespace event_listener_detail
{
void UpdateAiInput(const std::string &identity, uint64_t client_id, uint64_t activation_epoch)
{
    typing::Session().candidate_list().DropAiPick();
    const AiAssistantConfig config = GetConfiguredAiAssistant();
    const bool usable = config.enabled && typing::Session().Engine() &&
                        (typing::Session().Engine()->current_scheme_type() == SchemeType::Quanpin ||
                         typing::Session().Engine()->current_scheme_type() == SchemeType::Shuangpin) &&
                        typing::Session().Engine()->is_all_complete_pure_pinyin() &&
                        !typing::Session().Engine()->has_active_helpcode() && !identity.empty();
    (void)0;
    AiAssistant::Request request;
    if (usable)
    {
        request.pinyin_segments = SplitPinyin(typing::Session().Engine()->get_pinyin_segmentation());
        request.context = FanyImeIpc::StripCredentialLikeText(typing::Session().input_history().Text());
        request.identity = identity;
        request.config = config;
        if (config.provider == "jev")
            request.candidates =
                Jev::CandidatePool(typing::Session().Engine()->get_candidates(), request.pinyin_segments.size());
    }
    std::optional<AsyncRequestOrigin> origin;
    if (usable)
    {
        origin = AsyncRequestOrigin{client_id, activation_epoch, 0, identity};
        origin->engine_query = typing::Session().Engine()->online_query();
    }
    typing::Session().late_results().Issue(typing::Requester::Ai, std::move(origin), [&](uint64_t generation) {
        SessionOutlets().async.AiInputChanged(std::move(request), generation);
    });
}

typing::LateContext CurrentLateContext()
{
    typing::LateContext context;
    context.has_session = static_cast<bool>(typing::Session().Engine());
    context.sub_page_open = IsCandidateSubPageActive();
    context.user_selecting = typing::Session().candidate_list().ui.selection_started;
    context.highlight_moved = typing::Session().candidate_list().ui.page_index != 0 ||
                              typing::Session().candidate_list().ui.selected_index_in_page != 0;
    context.creating_word = typing::Session().composition().creating_word.active;
    context.list_empty = typing::Session().candidate_list().ui.items.empty();
    context.english_mode = typing::Session().english_input_mode();
    context.ui_less = IsUiLessMode();
    return context;
}

namespace
{
bool ShouldConvertCandidateTextIn(const std::string &character_set, bool radical_candidate_list)
{
    const SchemeType scheme =
        typing::Session().Engine() ? typing::Session().Engine()->current_scheme_type() : SchemeType::Quanpin;
    return FanyImeIpc::ShouldConvertCandidateTextToTraditional(character_set == "traditional", scheme,
                                                               radical_candidate_list);
}

bool ShouldConvertCandidateText(bool radical_candidate_list)
{
    return ShouldConvertCandidateTextIn(GetConfiguredCharacterSet(), radical_candidate_list);
}

std::string ToTraditionalText(const std::string &text)
{
    return ChineseConverter::ToTraditional(text);
}

std::vector<std::string> TraditionalSpellingsOfText(const std::string &text)
{
    return FanyImeIpc::TraditionalSpellingsOf(text, ChineseConverter::OpenCcTraditionalSpellingIndex(),
                                              ChineseConverter::UserTraditionalRegion());
}
} // namespace

std::string CandidateTextForOutput(const std::string &text)
{
    if (!ShouldConvertCandidateText(/*radical_candidate_list=*/false))
        return text;
    return ToTraditionalText(text);
}

bool IsRadicalCandidateListActive()
{
    return typing::Session().Engine() &&
           FanyImeIpc::IsRadicalCandidateList(
               /*radical_mode_triggered=*/typing::Session().composition().InMode(typing::SpecialMode::Radical),
               /*translation_page_active=*/typing::Session().candidate_list().TranslationPageActive(),
               /*raw=*/typing::Session().Engine()->get_pinyin_sequence_with_cases());
}

std::string ShownCandidateCharacterSet()
{
    // 主列表按记下的字形展开过写法，显示与上屏要用同一个字形，所以读记下的值。
    // 译文页、日期页的项没有展开过写法，切换字形时也不换写法（见 RespellCandidatesForCharacterSetChange），
    // 读当前配置才能让这一页跟着切换后的字形显示。
    return IsCandidateSubPageActive() ? GetConfiguredCharacterSet() : typing::Session().candidate_list().CharacterSet();
}

std::string CandidateOutputText(const WordItem &item)
{
    const bool convert = ShouldConvertCandidateTextIn(ShownCandidateCharacterSet(), IsRadicalCandidateListActive());
    return FanyImeIpc::CandidateOutputTextFor(item, convert, ToTraditionalText);
}

namespace
{
// 一次展开里查询写法记录与转换写法的累计墙钟上限，从第一次查询算起。候选很多（单字母追加批）或 CPU 满载时
// 可能用尽，用尽后剩下的候选按地区默认排序。
constexpr std::int64_t kRememberedSpellingLookupBudgetMs = 50;

std::int64_t SteadyClockMilliseconds()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

std::vector<WordItem> WithTraditionalVariantsFor(std::vector<WordItem> items, const std::string &character_set)
{
    if (!ShouldConvertCandidateTextIn(character_set, IsRadicalCandidateListActive()))
        return items;
    return FanyImeIpc::ExpandTraditionalVariants(
        std::move(items), ChineseConverter::OpenCcTraditionalSpellingIndex(), ChineseConverter::UserTraditionalRegion(),
        FanyImeIpc::WithLookupBudget(SessionOutlets().learning.RememberedSpellingFromUserJournal(),
                                     kRememberedSpellingLookupBudgetMs, SteadyClockMilliseconds),
        /*list_native_forms=*/!FanyNamedPipe::CanExpandCandidatesKeepingPagePosition());
}

std::vector<WordItem> WithTraditionalVariants(std::vector<WordItem> items)
{
    return WithTraditionalVariantsFor(std::move(items), typing::Session().candidate_list().CharacterSet());
}

std::string RegionalFirstSpellingOfText(const std::string &text)
{
    const auto spellings = TraditionalSpellingsOfText(text);
    return spellings.empty() ? text : spellings.front();
}

std::string FirstSpellingOfText(const std::string &text)
{
    if (!ShouldConvertCandidateTextIn(ShownCandidateCharacterSet(), /*radical_candidate_list=*/false))
        return text;
    return RegionalFirstSpellingOfText(text);
}

FanyImeIpc::ChosenText CreatingWordChosenText()
{
    const auto &creating_word = typing::Session().composition().creating_word;
    // 选完上一段之后切过字形时，前缀仍按旧字形显示，整串取第一写法会把它改成新字形。
    const bool same_character_set = creating_word.first_segment_character_set.empty() ||
                                    creating_word.first_segment_character_set == ShownCandidateCharacterSet();
    return {creating_word.word, creating_word.output_text, creating_word.all_first_spellings && same_character_set};
}

FanyImeIpc::CandidateSpellingSettings CandidateListSpellingSettings()
{
    return {ChineseConverter::OpenCcTraditionalSpellingIndex(), ChineseConverter::UserTraditionalRegion(),
            typing::Session().candidate_list().CharacterSet() == "traditional",
            typing::Session().Engine() ? typing::Session().Engine()->current_scheme_type() : SchemeType::Quanpin,
            IsRadicalCandidateListActive()};
}

FanyImeIpc::VariantChoiceScope CurrentVariantChoiceScope(const WordItem &item)
{
    const bool japanese_scheme =
        item.scheme == SchemeType::JapaneseRomaji ||
        (typing::Session().Engine() && typing::Session().Engine()->current_scheme_type() == SchemeType::JapaneseRomaji);
    const bool zhuyin_scheme =
        item.scheme == SchemeType::Zhuyin ||
        (typing::Session().Engine() && typing::Session().Engine()->current_scheme_type() == SchemeType::Zhuyin);
    return {ShownCandidateCharacterSet() == "traditional", japanese_scheme, IsRadicalCandidateListActive(),
            zhuyin_scheme};
}

namespace
{
void VoidOnlineRequests()
{
    FanyNamedPipe::CancelCloudCandidateRequest();
    UpdateAiInput("");
    typing::Session().annotations().CancelTranslationRequest();
    SessionOutlets().async.ClearTranslations();
    SessionOutlets().async.ClearCloudTranslations();
}
} // namespace

void NoteKeyField(uint64_t client_id, uint64_t activation_epoch, bool sensitive_field)
{
    const bool was_sensitive = typing::Session().input_history().SensitiveField();
    if (typing::Session().input_history().OnFocus(client_id, activation_epoch, sensitive_field) &&
        typing::Session().Engine())
        typing::Session().Engine()->set_rescoring_context(typing::Session().input_history().Text());
    if (was_sensitive != sensitive_field)
        VoidOnlineRequests();
}

// 每次提交都把上屏文本追加进 AI 联想的上下文，并按 UTF-8 边界裁剪到 kAiContextMaxBytes。
// committed_word 是候选的内部文字，原样追加：上下文的读方按简体工作，不要传显示用的繁体。
// 造词过程中每选中一段都会各自调用一次，因此这里只追加本次提交的那一段。
void AppendAiContext(const std::string &committed_word)
{
    // 同一份上屏历史也是神经整句重排的前文（青简那边叫 InputHistory）：下一次查询会随
    // QueryRequest 下发到词典层。词典层自己按 RerankOptions::context_chars 取末尾若干字。
    if (typing::Session().input_history().Append(committed_word) && typing::Session().Engine())
        typing::Session().Engine()->set_rescoring_context(typing::Session().input_history().Text());
}

typing::EngineReadout ReadCompositionEngine()
{
    if (!typing::Session().Engine())
        return {};
    auto forms = typing::Session().Engine()->get_shuangpin_preedit_forms();
    return {typing::Session().Engine()->current_scheme_type(),
            typing::Session().Engine()->get_pinyin_sequence_with_cases(),
            typing::Session().Engine()->get_pinyin_segmentation_with_cases(),
            {std::move(forms.raw), std::move(forms.quanpin)}};
}

typing::CompositionContext CurrentCompositionContext()
{
    return {typing::Session().english_input_mode(), CurrentVModeTrigger()};
}

void SyncShuangpinPreeditForms()
{
    typing::Session().composition().SyncShuangpinForms(ReadCompositionEngine(), CurrentCompositionContext());
}

std::wstring BuildTsfPreedit(const std::wstring &word, const std::string &raw)
{
    return typing::FormatTsfPreedit(typing::Session().composition().View(), ConfiguredPreeditSettings(), word, raw);
}

std::wstring GetTsfPreedit()
{
    return BuildTsfPreedit(string_to_wstring(typing::Session().composition().creating_word.prefix_text),
                           typing::Session().composition().raw_input_with_cases);
}

std::wstring BuildCreateWordPipePayload(const std::string &remaining_raw_input_with_cases,
                                        const std::string &current_output_text, std::optional<std::size_t> caret)
{
    // display_preedit matches the candidate-window preedit (汉字 + 剩余分词).
    // Legacy TSF only reads the first two fields.
    const std::wstring remaining = string_to_wstring(remaining_raw_input_with_cases);
    const std::wstring word = string_to_wstring(current_output_text);
    const std::wstring preedit = BuildTsfPreedit(word, remaining_raw_input_with_cases);
    return FanyImeCreatingWord::Format({remaining, word, preedit, caret});
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
void NoteCandidateUiInteraction(uint64_t page_generation)
{
    Pages().pages.NoteInteraction(page_generation);
}

void NoteCandidatePagePainted(uint64_t page_generation, int shown_count)
{
    event_listener_detail::NoteCandidatePagePainted(page_generation, shown_count);
}

void SetCandidateWindowPhase(FanyImeIpc::WindowPhase phase)
{
    Pages().pages.SetPhase(phase);
}

bool IsCandidateWindowOnScreen()
{
    return Pages().pages.OnScreen();
}

std::uint64_t LastPaintedCandidatePageGeneration()
{
    return Pages().pages.LastPaintedGeneration();
}

std::string DescribeCandidateState()
{
    const auto page = Global::LoadCandidatePageSnapshot();
    // 丢页之后已发布的组合视图还停在上一次输入，不能当成还在输入。
    const auto composition = page->generation == 0 ? std::make_shared<const typing::CompositionView>()
                                                   : Global::published_composition.Load();
    FanyImeIpc::CandidateStateSource source{*composition, *page, Pages().pages.Phase(),
                                            Pages().pages.LastPaintedGeneration(),
                                            SnapshotCandidateUiOwner().client_id};
    {
        std::lock_guard lock(g_status_snapshot_mutex);
        source.status = g_latest_status_snapshot;
        source.english_candidates = g_latest_english_input_mode;
    }
    return FanyImeIpc::BuildCandidateStateReply(source);
}

FanyImeTemporaryJapanese::Policy TemporaryJapanesePolicy()
{
    // Keep the underlying Chinese scheme available to TSF's queued language-switch projection.
    const auto scheme = GetConfiguredInputScheme();
    const bool allowed =
        GetConfiguredRModeEnabled() &&
        (GetActiveInputMode() == "japanese" || scheme == SchemeType::Quanpin || scheme == SchemeType::Shuangpin);
    std::lock_guard lock(g_status_snapshot_mutex);
    return static_cast<FanyImeTemporaryJapanese::Policy>(
        (allowed ? FanyImeTemporaryJapanese::Allowed : 0) |
        FanyImeTemporaryJapanese::InlineStyleBits(GetConfiguredJapanesePreeditStyle(false)) |
        (GetConfiguredJapaneseSchema() == "jis_kana"
             ? FanyImeTemporaryJapanese::JisKana
             : (GetConfiguredJapaneseEditByKana() ? FanyImeTemporaryJapanese::EditByKana : 0)) |
        (g_latest_english_input_mode ? FanyImeTemporaryJapanese::EnglishCandidates : 0));
}

std::wstring TemporaryJapanesePolicyPayload()
{
    return std::wstring(1, FanyImeTemporaryJapanese::ToPayload(TemporaryJapanesePolicy()));
}

void CancelCloudCandidateRequest()
{
    typing::Session().late_results().Issue(typing::Requester::Cloud, std::nullopt, [](uint64_t generation) {
        SessionOutlets().async.CloudInputChanged({}, false, generation);
    });
}

void RegisterStatusSnapshotWindow(HWND toolbar_window)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_status_snapshot_window = toolbar_window;
    if (g_latest_status_snapshot >= 0 && g_status_snapshot_window && IsWindow(g_status_snapshot_window))
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_STATUS,
                    FanyImeIpc::WithCapsLockBit(g_latest_status_snapshot,
                                                SessionOutlets().window.GetServerCapsLockState() != 0),
                    0);
    }
    if (g_status_snapshot_window && IsWindow(g_status_snapshot_window))
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_ENGLISH_INPUT_MODE, g_latest_english_input_mode ? 1 : 0, 0);
    }
}

bool SendCurrentDataToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id, typing::KeyReply reply)
{
    UINT msg_type = reply.type;
    if (msg_type == Global::DataFromServerMsgType::Normal &&
        typing::Session().candidate_list().ui.selected_text.empty() && typing::Session().Engine() &&
        !typing::Session().Engine()->get_pinyin_sequence_with_cases().empty())
    {
        // A Normal reply with no text commits nothing but still clears the
        // Server composition, while TSF treats it as an empty commit. Every
        // caller that commits text must name it; turn the anomaly into the
        // no-op reply the TSF already understands.
        CAND_DIAG_LOGF(L"normal-empty-candidate-guard request={} input_units={}", request_id,
                       typing::Session().Engine()->get_pinyin_sequence_with_cases().size());
        typing::Session().candidate_list().ui.selected_text = L"OutofRange";
        msg_type = Global::DataFromServerMsgType::OutofRange;
    }
    const bool commits_text = msg_type == Global::DataFromServerMsgType::Normal ||
                              msg_type == Global::DataFromServerMsgType::CommitExactText ||
                              msg_type == Global::DataFromServerMsgType::NormalVerbatim;
    const bool long_commit =
        commits_text && FanyImeLongCommitText::NeedsLongCommit(typing::Session().candidate_list().ui.selected_text);
    if (long_commit &&
        (!SessionOutlets().reply.ClientNegotiatedLongCommitText(client_id) ||
         typing::Session().candidate_list().ui.selected_text.size() > FanyImeLongCommitText::kMaxTextChars))
    {
        // An older DLL cannot take the text (it would read the unknown reply type as a broken pipe), and nothing
        // may exceed the wire cap. Answer like an out-of-range selection: nothing is committed and the Server keeps
        // its composition, so both sides still agree.
        DIAG_LOGF(L"[ipc] long-commit-refused request={} client={} chars={}", request_id, client_id,
                  typing::Session().candidate_list().ui.selected_text.size());
        typing::Session().candidate_list().ui.selected_text = L"OutofRange";
        return SendCurrentDataToClient(client_id, activation_epoch, request_id,
                                       {Global::DataFromServerMsgType::OutofRange});
    }
    FANY_IPC_LOGF(L"[msime]: [ipc] send-current-data: msg_type={}, text={}", msg_type,
                  typing::Session().candidate_list().ui.selected_text);
    const ULONGLONG send_started_at_ms = GetTickCount64();
    const bool sent =
        long_commit
            ? SessionOutlets().reply.SendLongCommitTextToTsfClient(client_id, activation_epoch, msg_type, request_id,
                                                                   typing::Session().candidate_list().ui.selected_text)
            : SessionOutlets().reply.SendToTsfClientViaNamedpipe(client_id, activation_epoch, msg_type, request_id,
                                                                 typing::Session().candidate_list().ui.selected_text);
    const ULONGLONG send_elapsed_ms = GetTickCount64() - send_started_at_ms;
    if (!sent || send_elapsed_ms >= 8)
    {
        DIAG_LOGF(L"[key-latency] side=server stage=reply-send request={} client={} epoch={} elapsed_ms={} sent={}",
                  request_id, client_id, activation_epoch, send_elapsed_ms, sent);
    }
    if (sent &&
        (msg_type == Global::DataFromServerMsgType::Normal ||
         msg_type == Global::DataFromServerMsgType::CommitExactText ||
         msg_type == Global::DataFromServerMsgType::NormalVerbatim) &&
        SessionOutlets().reply.IsPipeActivationCurrent(client_id, activation_epoch))
    {
        ClearState();
    }
    return sent;
}

namespace
{
std::wstring BuildUiLessPagePayload(const std::wstring &preedit)
{
    const std::wstring page = BuildUiLessCandidatePageW();
    SessionOutlets().reply.WriteDataToSharedMemory(page, true);
    auto &ui = typing::Session().candidate_list().ui;
    const int selection = ui.page_words.empty()
                              ? 0
                              : std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
    return FanyImeUiLessPage::Format(preedit, page, selection, Pages().pages.LastPublishedGeneration());
}
} // namespace

bool SendUiLessCompositionToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    std::wstring preedit;
    if (typing::CarriesPreedit(GlobalSettings::getTsfPreeditStyle(),
                               typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese),
                               typing::Session().Engine() &&
                                   typing::Session().Engine()->current_scheme_type() == SchemeType::Quanpin))
    {
        preedit = GetTsfPreedit();
    }
    if (!typing::Session().english_input_mode() && typing::Session().Engine() &&
        typing::Session().Engine()->current_scheme_type() == SchemeType::Zhuyin)
    {
        preedit =
            FanyImeZhuyin::EncodePreeditListOpen(std::move(preedit), typing::Session().Engine()->zhuyin_list_open());
    }
    typing::Session().candidate_list().ui.selected_text = BuildUiLessPagePayload(preedit);
    return SendCurrentDataToClient(client_id, activation_epoch, request_id,
                                   {Global::DataFromServerMsgType::UiLessComposition});
}

void PushUiLessCandidatesToOwner()
{
    if (!IsUiLessMode())
    {
        return;
    }
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    if (!owner || !SessionOutlets().reply.IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
    {
        return;
    }
    // Preedit is left empty: the push only replaces the list, composition text belongs to the key path.
    SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
        owner.client_id, owner.activation_epoch,
        Global::DataFromServerMsgTypeToTsfWorkerThread::UiLessCandidatesChanged, BuildUiLessPagePayload(L""));
}

void ClearState()
{
    ResetRescoreRequeryBudget();
    ClearCandidateUiOwner();
    UpdateCloudInput("");
    UpdateEnglishInput("");
    typing::Session().late_results().ExpectEnglishAnswer(false);
    // The gloss cache survives the composition: the next one starts from the
    // same common words, and its first frame should already carry them.
    typing::Session().annotations().CancelTranslationRequest();
    typing::Session().candidate_list().DropSubPage();
    SessionOutlets().async.ClearTranslations();
    SessionOutlets().async.ClearCloudTranslations();
    UpdateMixedInput({});
    UpdateAiInput("");
    /* Clear dict engine state */
    typing::Session().Engine()->reset_state();
    typing::Session().engine_sessions().LeaveTemporary();
    /* 造词的状态也要清理 */
    typing::Session().composition().Reset();
    HideCandidateWindowAndDropItems();
}
} // namespace FanyNamedPipe

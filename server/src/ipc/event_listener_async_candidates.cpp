// 异步候选结果回到任务线程后的合并：云联想、AI 联想、神经重排、专用英文、译文，以及混输
// （英文、emoji、颜文字、日期时间）。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/candidate_requery_policy.h"
#include "ipc/candidate_rescore_budget.h"
#include "ipc/candidate_translation_query.h"
#include "ipc/translation_page_visibility.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "global/globals.h"
#include "typing/candidate_merge.h"
#include "engine/core/candidate_traits.h"
#include "engine/japanese/romaji_converter.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "cloud/cloud_translation.h"
#include "ai/ai_assistant.h"
#include "ai/jev_candidate_policy.h"
#include "english/english_candidate_text_policy.h"
#include "english/english_ime.h"
#include "config/ime_config.h"
#include "mixed/mixed_candidates.h"
#include "utils/common_utils.h"
#include "log/candidate_diag_log.h"
#include "session/input_cadence.h"

using namespace event_listener_detail;

namespace event_listener_detail
{
void RefreshJevSelection()
{
    auto &list = typing::Session().candidate_list();
    const typing::AiPick &ai_pick = list.AiPicked();
    if (ai_pick.word.empty())
        return;
    const auto &config = GetConfiguredAiAssistant();
    const auto origin =
        typing::Session().late_results().Find(typing::Requester::Ai, ai_pick.identity, ai_pick.generation);
    const auto current = typing::Session().Engine() ? typing::Session().Engine()->online_query() : std::nullopt;
    typing::LateContext context = CurrentLateContext();
    context.enabled = config.enabled && config.provider == "jev";
    context.owner_current = SessionOutlets().reply.IsPipeActivationCurrent(origin.client_id, origin.activation_epoch);
    context.has_engine_query = origin.engine_query && current;
    context.input_matches = context.has_engine_query && Jev::SameQuery(*origin.engine_query, *current) &&
                            typing::Session().Engine()->get_pinyin_segmentation() == ai_pick.identity;
    if (typing::Session().late_results().Judge(typing::Source::JevRefresh, {ai_pick.identity, ai_pick.generation},
                                               context) != typing::Verdict::Accept)
    {
        list.DropAiPick();
        return;
    }
    auto &ui = typing::Session().candidate_list().ui;
    if (!context.sub_page_open && !context.highlight_moved && !Jev::Promote(ui.items, ai_pick.word))
        list.DropAiPick();
}
} // namespace event_listener_detail

namespace
{
void PublishMergedList()
{
    typing::Session().candidate_list().ShowFromFirstPage();
    RefreshCandidatePageUiAsync();
    FanyNamedPipe::PushUiLessCandidatesToOwner();
}

typing::OnlineRules OnlineCandidateRules(const metasequoia::OnlineQuery &query, const std::string &candidate,
                                         CandidateSource source)
{
    typing::OnlineRules rules;
    // The engine checks the original session and composition before caching the result.
    rules.accept = [&query, &candidate, source]() -> std::optional<WordItem> {
        if (!typing::Session().Engine()->apply_online_candidate(query, candidate, source))
            return std::nullopt;
        for (const WordItem &item : typing::Session().Engine()->get_candidates())
        {
            if (item.word == candidate && item.source == source)
                return item;
        }
        return std::nullopt;
    };
    rules.placement = FanyNamedPipe::CurrentEnglishPlacement;
    return rules;
}
} // namespace

namespace FanyNamedPipe
{
void ApplyCloudCandidate(const std::string &candidate, const std::string &pinyin, uint64_t generation,
                         const std::optional<metasequoia::OnlineQuery> &query)
{
    // A callback can become stale after enqueueing, while earlier key tasks run.
    // 译文页占用着同一份 items，异步候选必须等它退出再合并，否则会把译文冲掉。
    typing::LateContext context = CurrentLateContext();
    context.enabled = GetConfiguredCloudCandidatesEnabled();
    context.candidate_empty = candidate.empty();
    const auto cloud_query_state = typing::Session().Engine()
                                       ? typing::Session().Engine()->get_cloud_query_state()
                                       : decltype(typing::Session().Engine()->get_cloud_query_state()){};
    context.input_matches = !cloud_query_state.query_text.empty() && cloud_query_state.query_text == pinyin;
    context.has_engine_query = query.has_value();
    if (typing::Session().late_results().Judge(typing::Source::Cloud, {pinyin, generation}, context) !=
        typing::Verdict::Accept)
        return;

    const bool preserve_single_kana_pair =
        typing::Session().Engine()->current_scheme_type() == SchemeType::JapaneseRomaji &&
        japanese::IsSingleKanaConversion(japanese::ConvertRomaji(typing::Session().Engine()->get_pinyin_sequence()));
    if (!typing::MergeOnlineCandidate(
            typing::Session().candidate_list().ui.items, {pinyin, candidate, CandidateSource::CloudSuggestion},
            {typing::kCloudSlot, preserve_single_kana_pair ? size_t{2} : size_t{1}}, CandidateListSpellingSettings(),
            OnlineCandidateRules(*query, candidate, CandidateSource::CloudSuggestion)))
        return;
    PublishMergedList();
}

bool RequeryCandidatesPreservingOnline(const FanyImeIpc::CandidateUiOwner &owner)
{
    const std::vector<WordItem> before = typing::Session().Engine()->get_candidates();
    const int live_page_size = typing::Session().candidate_list().ui.page_size > 0
                                   ? typing::Session().candidate_list().ui.page_size
                                   : GetConfiguredCandidatePageSize();
    const size_t page_size = static_cast<size_t>((std::max)(live_page_size, 1));
    const auto first_page = [page_size](const std::vector<WordItem> &items) {
        const size_t count = (std::min)(page_size, items.size());
        return std::vector<WordItem>(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(count));
    };
    const std::vector<WordItem> before_page = first_page(typing::Session().candidate_list().ui.items);
    // 云/AI 候选只活在 series cache 里，reset_cache 会把它们一起清掉，而它们的请求早已回来、不会
    // 再发一次——不补回来，重查一落地它们就从列表里消失了。重查不推进在线请求的 generation，
    // 所以用当前的 online_query 原样回填即可；回填时若同一句已被整句候选占了，引擎自己会拒绝。
    std::vector<WordItem> online_items;
    std::copy_if(before.begin(), before.end(), std::back_inserter(online_items),
                 [](const WordItem &item) { return is_online_suggestion_source(item.source); });
    // 只失效整句那层：逐前缀的词库查询和切分与重排无关，保持热缓存，下一键也不会变冷。
    // 不用 reset_cache——它自己会先冷算一遍候选，这里紧接着又算一遍。
    typing::Session().Engine()->reset_sentence_cache();
    typing::Session().Engine()->recompute_candidates();
    if (!online_items.empty())
    {
        if (const auto query = typing::Session().Engine()->online_query())
        {
            for (const WordItem &item : online_items)
                typing::Session().Engine()->apply_online_candidate(*query, item.word, item.source);
        }
    }
    // 首屏没变就不请求重画，但内部列表仍然要更新：用户马上翻页时读的是 ui.items，不能让他看到旧的后几页。
    PrepareCandidateList(owner.client_id, owner.activation_epoch);
    const std::vector<WordItem> after_page = first_page(typing::Session().candidate_list().ui.items);
    const bool visible_changed = FanyImeIpc::VisibleCandidatePageChanged(before_page, after_page, page_size);
    if (visible_changed)
        RequestShowCandidateWindowDeferred();
    PushUiLessCandidatesToOwner();
    return visible_changed;
}

// 候选列表当初是按词格的静态顺序发出去的，因为打分那会儿还没算完。现在算完了：把引擎的候选缓存
// 丢掉重查一次，这一次 quanpin::make_neural_reranker 能在结果表里查到顺序，整句就落到它该在的位
// 置上。重查本身不碰模型，走的还是词格那条快路。
//
// 后台线程算的可能已经是上一次输入的了（用户没停手），所以这里不认「哪一批」，只看重查出来的词
// 序有没有真的变：没变就一个字节都不动 UI。这既挡掉了过期结果，也挡掉了模型弃权的情况。
void RunIdleRequeryTask()
{
    FanyImeIpc::CandidateUiOwner owner;
    typing::IdleRequeryActions actions;
    actions.context = [&owner] {
        typing::LateContext context = CurrentLateContext();
        // 守卫和 ApplyRescoredOrder 一致：造词/译文页占着、用户已开始选词、候选页已经
        // 不在了，都不该拿引擎结果去覆盖界面。英文输入与日语等非拼音方案没有可重排的
        // 拼音整句，而且 PrepareCandidateList 在英文模式下会故意发出空页，直接跳过。
        // 五笔本身没有拼音整句，但开了拼音混输时同一个混合查询会把全拼词典的整句一并
        // 算出来（见 ImeSession::refresh_candidates 的混输分支），停手后同样要补这一次。
        if (typing::Session().Engine())
        {
            const SchemeType scheme = typing::Session().Engine()->current_scheme_type();
            context.supported_scheme = scheme == SchemeType::Quanpin || scheme == SchemeType::Shuangpin ||
                                       (scheme == SchemeType::Wubi && GetConfiguredWubiMixedPinyin());
        }
        owner = SnapshotCandidateUiOwner();
        context.owner_current =
            owner && SessionOutlets().reply.IsPipeActivationCurrent(owner.client_id, owner.activation_epoch);
        return context;
    };
    actions.restore_configuration = [] { typing::Session().Engine()->refresh_configuration(); };
    actions.requery = [&owner] {
        // typing::Session().candidate_list().ui.items 是按键时那份副本，重查后必须重新组页才看得到新的
        // 整句候选；只刷新页面会把旧列表再发一遍。与 ApplyRescoredOrder 共用同一段。
        // 首屏变了才请求重画，没变则不动界面。
        (void)RequeryCandidatesPreservingOnline(owner);
    };
    typing::RunIdleRequery(typing::Session().late_results(), TypingInProgress(), actions);
}

void ApplyRescoredOrder()
{
    // 造词界面和译文页各自占着 items，重排不该去动它们。
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    typing::LateContext context = CurrentLateContext();
    context.owner_current =
        owner && SessionOutlets().reply.IsPipeActivationCurrent(owner.client_id, owner.activation_epoch);
    if (typing::Session().late_results().Judge(typing::Source::Rescore, context) != typing::Verdict::Accept)
        return;
    const std::string input = typing::Session().Engine()->get_pinyin_sequence_with_cases();
    if (!typing::Session().late_results().TryAcquireRescore(input))
    {
        if (!input.empty())
        {
            CAND_DIAG_LOGF(L"rescore requery capped count={} input_units={}",
                           typing::Session().late_results().RescoreRequests(), input.size());
        }
        return;
    }
    (void)RequeryCandidatesPreservingOnline(owner);
}

void ResetRescoreRequeryBudget()
{
    typing::Session().late_results().ResetRescoreBudget();
}

void ApplyAiCandidate(const std::string &candidate, const std::string &identity, uint64_t generation,
                      const std::optional<metasequoia::OnlineQuery> &engine_query)
{
    typing::LateContext context = CurrentLateContext();
    context.has_engine_query = engine_query.has_value();
    context.enabled = GetConfiguredAiAssistant().enabled;
    context.candidate_empty = candidate.empty();
    if (context.has_session)
    {
        context.supported_scheme = typing::Session().Engine()->current_scheme_type() == SchemeType::Quanpin ||
                                   typing::Session().Engine()->current_scheme_type() == SchemeType::Shuangpin;
        context.complete_pinyin = typing::Session().Engine()->is_all_complete_pure_pinyin();
        context.helpcode_active = typing::Session().Engine()->has_active_helpcode();
        context.input_matches = typing::Session().Engine()->get_pinyin_segmentation() == identity;
    }
    if (typing::Session().late_results().Judge(typing::Source::Ai, {identity, generation}, context) !=
        typing::Verdict::Accept)
        return;
    auto &items = typing::Session().candidate_list().ui.items;
    if (GetConfiguredAiAssistant().provider == "jev")
    {
        const auto current = typing::Session().Engine()->online_query();
        context.input_matches = current && Jev::SameQuery(*engine_query, *current);
        if (typing::Session().late_results().Judge(typing::Source::JevPick, context) != typing::Verdict::Accept)
            return;
        // The server owns this presentation order; preserve each WordItem's original metadata
        // so selecting a partial or dictionary candidate still follows the normal commit path.
        if (!Jev::Promote(items, candidate))
            return;
        typing::Session().candidate_list().PickByAi({candidate, identity, generation});
        RefreshCandidatePageUiAsync();
        PushUiLessCandidatesToOwner();
        return;
    }
    if (!typing::MergeOnlineCandidate(items, {identity, candidate, CandidateSource::AiSuggestion}, {typing::kAiSlot},
                                      CandidateListSpellingSettings(),
                                      OnlineCandidateRules(*engine_query, candidate, CandidateSource::AiSuggestion)))
        return;
    PublishMergedList();
}

// 专用英文（英文状态、Shift+Y）的整页英文候选。中文里混进来的英文走 ApplyMixedCandidates。
void ApplyEnglishCandidates(std::vector<WordItem> candidates, const std::string &input, uint64_t generation)
{
    const std::string session_input = typing::Session().Engine() != nullptr
                                          ? typing::Session().Engine()->get_pinyin_sequence_with_cases()
                                          : std::string{};
    const bool y_mode = typing::Session().composition().EnglishModeHasInput(session_input);
    const bool dedicated_mode = typing::Session().english_input_mode() || y_mode;
    typing::LateContext context = CurrentLateContext();
    context.dedicated_english = dedicated_mode;
    context.backend_current =
        dedicated_mode && SessionOutlets().async.EnglishIsCurrent(input, generation, dedicated_mode);
    context.input_matches = (y_mode ? session_input.substr(1) : session_input) == input;
    if (typing::Session().late_results().Judge(typing::Source::English, context) != typing::Verdict::Accept)
        return;

    typing::EnglishAnswerRules rules;
    rules.fix_positions = [](const std::string &key, std::vector<WordItem> &answer) {
        user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), key, answer, false, {}, false);
    };
    typing::Session().candidate_list().ui.items =
        typing::EnglishAnswerList(std::move(candidates), input, y_mode, rules);
    typing::Session().candidate_list().ui.selection_started = false;
    typing::Session().late_results().ExpectEnglishAnswer(false);
    PublishMergedList();
}

namespace
{
std::string EnglishCandidateDetailKey(const WordItem &item)
{
    if (item.source != CandidateSource::EnglishDictionary && item.source != CandidateSource::Generated)
        return {};
    if (item.english_phrase)
        return EnglishIme::PhraseDetailKey(item.word);
    return EnglishIme::DetailKey(item.source == CandidateSource::EnglishDictionary && !item.pinyin.empty(), item.pinyin,
                                 item.word);
}

} // namespace

std::string DrDictDockWord(const WordItem &highlighted)
{
    // 只在英文候选模式、开了词典联动和停靠弹窗时；UILess 宿主自己画候选，没有可贴的候选窗。
    if (!typing::Session().english_input_mode() || !GetConfiguredDrDictEnglishPopup() || IsUiLessMode() ||
        IsCandidateSubPageActive() || typing::Session().input_history().SensitiveField())
        return {};
    return EnglishCandidateDetailKey(highlighted);
}

void ApplyCandidatePhonetics(std::vector<EnglishIme::Phonetic> phonetics)
{
    const bool found_any = typing::Session().annotations().StorePhonetics(std::move(phonetics));
    // 只请求过当前页缺的词，查到了就重组这一页把音标画上；一个都没有时画面不会变。
    typing::LateContext context = CurrentLateContext();
    context.found_any = found_any;
    if (typing::Session().late_results().Judge(typing::Source::PhoneticRepaint, context) != typing::Verdict::Accept)
        return;
    RefreshCandidatePageUiAsync();
}

void ApplyCandidateTranslations(std::vector<EnglishIme::TranslationResult> results, uint64_t generation, bool merge)
{
    typing::LateContext context = CurrentLateContext();
    context.backend_current = SessionOutlets().async.IsTranslationCurrent(generation);
    context.enabled = AnyCandidateTranslationsEnabled();
    context.translations_requested = typing::Session().annotations().HasTranslationSignature();
    context.supported_scheme =
        !typing::Session().Engine() || typing::Session().Engine()->current_scheme_type() != SchemeType::JapaneseRomaji;
    if (typing::Session().late_results().Judge(typing::Source::Gloss, context) != typing::Verdict::Accept)
        return;

    std::vector<EnglishIme::TranslationQuery> misses;
    // The page reads its glosses from the annotation cache when it is
    // built, so an unchanged map means the page on screen is already current.
    // Most lookups on a new keystroke hit words the previous page already
    // glossed; repainting for them cost a full candidate frame per keystroke.
    bool glosses_changed = false;
    std::vector<std::string> changed_keys;
    for (auto &result : results)
    {
        std::string gloss = std::move(result.gloss);
        // Merged results come from the cloud; an unmerged result carries the english.db
        // gloss unless it was empty and the cloud cache had to fill in.
        const bool from_dictionary = !merge && !gloss.empty();
        if (gloss.empty() && !merge)
            gloss = SessionOutlets().async.LookupTranslationCache(result.key, result.direction);
        const std::string identity = TranslationIdentity({result.key, result.direction});
        if (!gloss.empty())
        {
            if (!typing::Session().annotations().StoreGloss(identity, {std::move(gloss), from_dictionary}))
                continue;
            glosses_changed = true;
            changed_keys.push_back(result.key);
        }
        else if (!merge)
        {
            // The authoritative lookup found nothing: drop what an earlier
            // configuration may have cached for this word.
            if (typing::Session().annotations().DropGloss(identity))
            {
                glosses_changed = true;
                changed_keys.push_back(result.key);
            }
            FanyImeIpc::AddOnlineMiss(misses, result);
        }
    }
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    // Keys come from the live items slice rather than the drawn page_words. Every path that replaces or merges items
    // (set_items, ApplyMixedCandidates, the expansion merge) calls clear_page(), so a stale page shows up here as
    // empty page_words and always repaints. A page turn changes page_index ahead of its own rebuild, and that rebuild
    // is the next frame anyway, so the live slice is exactly the page whose glosses still matter.
    const std::vector<std::string> page_keys = CurrentPageTranslationKeys();
    const bool visible_gloss_changed = typing::Session().candidate_list().ui.page_words.empty() ||
                                       FanyImeIpc::AnyTranslatedKeyOnPage(page_keys, changed_keys);
    if (glosses_changed && visible_gloss_changed && owner &&
        SessionOutlets().reply.IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
        RefreshCandidatePageUiAsync();
    if (!merge)
        SessionOutlets().async.RequestTranslationMisses(std::move(misses), generation);
}

// 混输线程（MixedCandidates）查完一次输入后，把英文、emoji、颜文字、符号、日期时间一并合进当前候选，
// 只刷新一次候选窗。各来源的开关在这里再核一遍：请求发出后用户可能刚在设置页关掉了它。
void ApplyMixedCandidates(MixedCandidates::Result result, const std::string &input, uint64_t generation)
{
    typing::LateContext context = CurrentLateContext();
    context.enabled = GetConfiguredMixedCandidatesEnabled();
    context.backend_current = SessionOutlets().async.MixedIsCurrent(input, generation);
    if (context.has_session)
    {
        context.supported_scheme = typing::Session().Engine()->current_scheme_type() == SchemeType::Quanpin ||
                                   typing::Session().Engine()->current_scheme_type() == SchemeType::Shuangpin;
        context.input_matches = typing::Session().Engine()->get_pinyin_sequence_with_cases() == input;
    }
    if (typing::Session().late_results().Judge(typing::Source::Mixed, context) != typing::Verdict::Accept)
        return;

    typing::Session().candidate_list().NoteMixedRows(input);

    typing::MixedSwitches switches;
    switches.date_time = GetConfiguredDateTimeCandidatesEnabled();
    // UILess 宿主自己画候选，日期页是这边刷新候选窗换出来的，宿主那边看不到，入口点了也没反应，
    // 所以那里也不放。
    switches.date_time_menu = !IsUiLessMode() && GetConfiguredDateTimeMenuEnabled();
    switches.english = GetConfiguredEnglishCandidatesEnabled();
    switches.emoji = GetConfiguredEmojiMixedInputEnabled();
    switches.kaomoji = GetConfiguredKaomojiMixedInputEnabled();
    switches.symbol = GetConfiguredSymbolMixedInputEnabled();
    typing::MixedRules rules;
    rules.fix_english_positions = [](std::vector<WordItem> &english) {
        user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), EnglishRankingContextKey(),
                                               english, false);
    };
    rules.fix_listed_positions = [](std::vector<WordItem> &collapsed) {
        user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), CurrentRankingContextKey(),
                                               collapsed, false, {}, typing::Session().Engine()->has_active_helpcode());
    };
    rules.expand_spellings = WithTraditionalVariants;
    rules.placement = CurrentEnglishPlacement;
    if (typing::MergeMixedCandidates(typing::Session().candidate_list().ui.items, std::move(result), switches, rules))
        PublishMergedList();
}
} // namespace FanyNamedPipe

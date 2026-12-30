// 选词上屏：解析页内候选、等待候选窗渲染同步，以及 ProcessSelectionKey 的造词与调频学习。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include "ipc.h"
#include "conversion/chinese_converter.h"
#include "ipc/ai_context_policy.h"
#include "ipc/candidate_render_sync.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/chinese_ascii_spacing_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "utils/common_utils.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "english/english_candidate_text_policy.h"
#include "engine/core/candidate_traits.h"
#include "engine/local_modes/date_time_query.h"
#include "engine/local_modes/quick_phrase_query.h"
#include "log/candidate_diag_log.h"
#include "statistics/stats_candidate_capture.h"

using namespace event_listener_detail;

namespace
{
// NeedToCreateWord 带光标变体。可选第 4 字段（offset into remaining_raw）必须以
// CompositionRestore 协商为前提：旧 DLL 的解析器把第 2 个 '\t' 之后的尾部整个当
// display_preedit，未协商时追加会污染 inline preedit（AC8），此时帧与旧 Server 的
// plain builder 字节一致。协商侧前缀选词结算后光标归后缀首（0），必须显式携带，
// 否则 DLL 按省略语义把光标镜到末尾。串尾造词流 caret 恒在末尾，不带字段。
std::wstring BuildCreateWordPipePayloadWithCaret(bool client_supports_restore,
                                                 const std::string &remaining_raw_input_with_cases,
                                                 const std::string &current_output_text)
{
    std::optional<std::size_t> caret;
    if (FanyImeIpc::ShouldCreateWordFrameCarryCaret(client_supports_restore,
                                                    typing::Session().composition().caret_position,
                                                    remaining_raw_input_with_cases.size()))
    {
        caret = typing::Session().composition().caret_position;
    }
    return BuildCreateWordPipePayload(remaining_raw_input_with_cases, current_output_text, caret);
}

// 快捷短语组的调频：选中组里的一条让组前移，越过整组选了排在后面的普通候选让组后退。
// 编码要在 reset_state() 之前取；列表里有快捷短语就说明当前输入就是它们的编码。
// 名次按「每组写法算一个」数：快捷短语组在繁体写法展开之前放置（PlaceQuickPhrases），学到的槽位要和
// 放置时的计数一致。LearnEnglishSlot 用展开后的下标，因为英文在展开之后才摆放。
void LearnQuickPhraseOrder(const WordItem &selected, size_t absolute_index, const std::vector<WordItem> &items,
                           uint64_t client_id, uint64_t activation_epoch)
{
    if (!GetConfiguredQuickPhraseFrequencyEnabled() || absolute_index >= items.size())
        return;
    const auto group = std::find_if(items.begin(), items.end(),
                                    [](const WordItem &item) { return item.source == CandidateSource::QuickPhrase; });
    if (group == items.end())
        return;
    const size_t group_index = static_cast<size_t>(group - items.begin());
    // 混排只在纯小写输入下出现（PlaceQuickPhrases 同一条规则），编码带大写时列表里没有快捷短语组，
    // 这里再按同一条规则拦一次，防止学到的槽位对不上摆放时的坐标。
    const std::string code = typing::Session().Engine()->get_pinyin_sequence_with_cases();
    if (code.empty() || !std::all_of(code.begin(), code.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; }))
        return;
    if (selected.source == CandidateSource::QuickPhrase)
    {
        SessionOutlets().learning.EnqueueLearnQuickPhraseOrderTask(code, selected.word, absolute_index == group_index,
                                                                   0, client_id, activation_epoch);
        return;
    }
    const auto ordinary_rank =
        FanyImeIpc::QuickPhraseBypassRank(items, absolute_index, group_index, [](const WordItem &item) {
            return metasequoia::local_modes::counts_toward_quick_phrase_slot(item);
        });
    if (!ordinary_rank)
        return;
    SessionOutlets().learning.EnqueueLearnQuickPhraseOrderTask(code, "", false, static_cast<int>(*ordinary_rank),
                                                               client_id, activation_epoch);
}

// 混输英文槽位的调频，和快捷短语组同一套：选中占槽位的英文让它前移，越过它选了后面的候选让它后退。
// 槽位要在 reset_state() 之前取输入。专用英文模式和 Y 模式整页都是英文，不走槽位。
// 槽位与选中项都是展开后列表的下标：英文由 NormalizeMixedCandidateOrder 在繁体写法展开之后按显示位置
// 摆放；首位是原文行时下标从它后面数起，与归一化用槽位的坐标一致。LearnQuickPhraseOrder 按组计数，因为
// 快捷短语在展开之前放置。
void LearnEnglishSlot(const WordItem &selected, size_t absolute_index, const std::vector<WordItem> &items,
                      uint64_t client_id, uint64_t activation_epoch)
{
    if (!typing::Session().Engine() || typing::Session().english_input_mode() ||
        typing::Session().composition().EnglishModeHasInput(
            typing::Session().Engine()->get_pinyin_sequence_with_cases()) ||
        (typing::Session().Engine()->current_scheme_type() != SchemeType::Quanpin &&
         typing::Session().Engine()->current_scheme_type() != SchemeType::Shuangpin))
        return;
    const auto learning = FanyImeIpc::EnglishSlotLearningFor(selected, absolute_index, items,
                                                             static_cast<size_t>(FanyNamedPipe::EnglishSlotMaximum()));
    if (!learning)
        return;
    const std::string code = FanyNamedPipe::EnglishInputKey();
    const int english_index = static_cast<int>(learning->english_index);
    const int max_slot = static_cast<int>(learning->max_slot);
    if (learning->selected_index)
    {
        SessionOutlets().learning.EnqueueLearnEnglishSlotTask(
            code, english_index, static_cast<int>(*learning->selected_index), max_slot, client_id, activation_epoch);
        return;
    }
    SessionOutlets().learning.EnqueueLearnEnglishSlotTask(code, english_index, std::nullopt, max_slot, client_id,
                                                          activation_epoch);
}
} // namespace

namespace FanyNamedPipe
{
bool ResolveCandidateItem(int one_based_index, WordItem &item)
{
    if (!typing::Session().Engine() || one_based_index <= 0)
    {
        return false;
    }

    const auto &ui = typing::Session().candidate_list().ui;
    const size_t indexInPage = static_cast<size_t>(one_based_index - 1);
    if (indexInPage >= ui.page_words.size() || ui.page_index < 0 || ui.page_size <= 0)
    {
        return false;
    }

    const size_t pageStart = static_cast<size_t>(ui.current_page_start());
    if (pageStart > ui.items.size() || indexInPage >= ui.items.size() - pageStart)
    {
        return false;
    }

    item = ui.items[pageStart + indexInPage];
    return true;
}

// A digit/space selection settles against the live page_words, while the user is looking at the
// asynchronously painted snapshot. Pin-frequency reorders the page after every commit, so a
// keystroke that lands between publish and paint would commit a candidate the user never saw.
// Block until the UI echoes back the generation it painted (CandidatePages::WaitForPublishedPaint, woken by the echo),
// with a hard bound so a wedged UI thread cannot hang input: on timeout the selection continues with the current page
// and the miss is recorded in the diagnostic log. Runs on the IPC worker thread only.
void WaitForCandidateRenderSync(UINT keycode)
{
    const FanyImeIpc::PublishedPaintWait wait = WaitForPublishedCandidatePaint();
    if (!wait.needed)
    {
        return;
    }
    if (!wait.synced)
    {
        CAND_DIAG_LOGF(L"candidate-select-render-timeout key={} waited_ms={} current={} rendered={}",
                       FanyImeDiagnosticKey::Label(keycode, L'\0'), wait.waited_ms, wait.published, wait.painted);
        return;
    }
    CAND_DIAG_LOGF(L"candidate-select-render-synced key={} waited_ms={}", FanyImeDiagnosticKey::Label(keycode, L'\0'),
                   wait.waited_ms);
}

typing::KeyReply ProcessSelectionKey(UINT keycode, uint64_t client_id, uint64_t activation_epoch,
                                     int forced_index_in_page, bool count_first_word, bool resolve_live_page)
{
    typing::KeyReply reply{Global::DataFromServerMsgType::Normal};

    static bool isNeedUpdateWeight = false;
    isNeedUpdateWeight = false;

    if (typing::Session().candidate_list().TranslationPageActive())
    {
        // 译文页：选中的就是要上屏的完整文本，既不调频也不造词，更不能把译文当候选词学进库。
        const bool translation_page = HasCandidatePage();
        std::optional<FanyImeIpc::CandidateChoice> translation_choice;
        if (translation_page)
        {
            if (forced_index_in_page >= 0)
                translation_choice = CommitCandidateAt(forced_index_in_page);
            else if (keycode == VK_SPACE)
                translation_choice = CommitCandidateHighlighted();
            else if (keycode >= '1' && keycode <= '9')
                translation_choice = CommitCandidateSlot(static_cast<int>(keycode - '1'));
        }
        else if (forced_index_in_page < 0 && (keycode == VK_SPACE || (keycode >= '1' && keycode <= '9')))
        {
            WaitForCandidateRenderSync(keycode);
        }

        EnsureCandidatePageReady();
        auto &ui = typing::Session().candidate_list().ui;
        int index = forced_index_in_page >= 0
                        ? forced_index_in_page
                        : (keycode == VK_SPACE ? ui.selected_index_in_page : static_cast<int>(keycode - '1'));
        std::wstring selected;
        bool valid = false;
        if (translation_choice)
        {
            index = translation_choice->index_in_page;
            selected = translation_choice->page->snapshot->page_words[static_cast<std::size_t>(index)];
            valid = true;
        }
        else if (!translation_page && index >= 0 && static_cast<size_t>(index) < ui.page_words.size())
        {
            selected = ui.page_words[static_cast<std::size_t>(index)];
            valid = true;
        }
        if (!valid)
        {
            // 这一页没有这个序号：什么都不上屏，译文页原样留着。走 SELECT_BY_NUMBER 的
            // TSF 路径只认 Normal / OutofRange 两种回复，这里必须是后者。
            reply.type = Global::DataFromServerMsgType::OutofRange;
            return reply;
        }
        // 同理，上屏必须回 Normal：_HandleCandidateFinalize 只在 Normal 时写入文本，
        // 而且它写的就是 candidate_string 本身，不会再补标点。
        reply.type = Global::DataFromServerMsgType::Normal;
        ui.selected_text = std::move(selected);
        return reply;
    }

    const bool is_space = keycode == VK_SPACE;
    const bool is_digit_selection = keycode >= '1' && keycode <= '9';
    const bool is_direct_selection = forced_index_in_page >= 0;

    // Keyboard commits must decide on a page that belongs to the live composition. A missing or stale page is
    // rebuilt (and silently published to the module) before the module is asked. A mouse click names a candidate on
    // the page the user pointed at; rebuilding around it would change what that index means.
    if (!is_direct_selection)
    {
        const bool commit_page_ready = EnsureCandidatePageForComposition(client_id, activation_epoch);
        if (!commit_page_ready && !typing::Session().Engine()->get_pinyin_sequence_with_cases().empty())
        {
            CAND_DIAG_LOGF(L"commit-page-missing key={} input_units={} page_units={}",
                           FanyImeDiagnosticKey::Label(keycode, L'\0'),
                           typing::Session().Engine()->get_pinyin_sequence_with_cases().size(),
                           typing::Session().candidate_list().ui.page_words.size());
        }
    }

    // The module owns the rendered page. Ask it for the choice; only fall back to the live list when no page has
    // been published at all (for example before the first frame of a composition).
    const bool module_page = !resolve_live_page && HasCandidatePage();
    std::optional<FanyImeIpc::CandidateChoice> page_choice;
    if (module_page)
    {
        if (is_direct_selection)
            page_choice = CommitCandidateAt(forced_index_in_page);
        else if (is_space)
            page_choice = CommitCandidateHighlighted();
        else if (is_digit_selection)
            page_choice = CommitCandidateSlot(static_cast<int>(keycode - '1'));
    }
    else if (!is_direct_selection && (is_space || is_digit_selection))
    {
        // Keyboard selection must match the painted page. Mouse clicks carry an explicit index
        // (forced_index_in_page >= 0) and keep the old behavior: waiting cannot restore the intent of a
        // click that targeted a candidate of a page that is no longer on screen.
        WaitForCandidateRenderSync(keycode);
    }

    if (page_choice && page_choice->waited)
    {
        CAND_DIAG_LOGF(L"candidate-select-render-wait key={} timed_out={}", FanyImeDiagnosticKey::Label(keycode, L'\0'),
                       page_choice->timed_out);
    }

    EnsureCandidatePageReady();

    int index = is_direct_selection ? forced_index_in_page
                                    : (is_space ? typing::Session().candidate_list().ui.selected_index_in_page
                                                : static_cast<int>(keycode - '1'));
    int page_size = typing::Session().candidate_list().ui.page_size > 0
                        ? typing::Session().candidate_list().ui.page_size
                        : GetConfiguredCandidatePageSize();
    int page_index = typing::Session().candidate_list().ui.page_index;
    std::size_t absolute_index = static_cast<std::size_t>(typing::Session().candidate_list().ui.current_page_start()) +
                                 static_cast<std::size_t>(index);
    std::wstring selected_page_word;
    WordItem curWordItem;
    bool is_valid_selection = false;
    if (page_choice)
    {
        index = page_choice->index_in_page;
        page_size = page_choice->page->page_size > 0 ? page_choice->page->page_size : page_size;
        page_index = page_choice->page->snapshot->page_index;
        absolute_index = static_cast<std::size_t>(page_choice->absolute_index);
        selected_page_word = page_choice->page->snapshot->page_words[static_cast<std::size_t>(index)];
        curWordItem = page_choice->item;
        is_valid_selection = true;
    }
    else if (!module_page)
    {
        const bool within_page_size = !is_digit_selection || index < page_size;
        is_valid_selection = within_page_size && (is_direct_selection || is_space || is_digit_selection) &&
                             index >= 0 &&
                             static_cast<size_t>(index) < typing::Session().candidate_list().ui.page_words.size() &&
                             ResolveCandidateItem(index + 1, curWordItem);
        if (is_valid_selection)
            selected_page_word = typing::Session().candidate_list().ui.page_words[static_cast<std::size_t>(index)];
    }
    // A candidate with nothing to output must not end the composition with an empty commit.
    if (is_valid_selection && CandidateOutputText(curWordItem).empty())
        is_valid_selection = false;

    if (is_valid_selection && metasequoia::local_modes::is_date_time_menu_item(curWordItem))
    {
        // 「📅日期」入口不上屏：候选框换成整组日期格式，组合原样留着。回 OutofRange，TSF 收到它
        // 什么都不做（数字键、空格、鼠标点选三条路径都是），候选框由这边刷新。
        EnterDateTimeCandidatePage(metasequoia::local_modes::date_time_menu_keyword(curWordItem));
        typing::Session().candidate_list().ui.selected_text = L"OutofRange";
        reply.type = Global::DataFromServerMsgType::OutofRange;
        return reply;
    }

    if (is_valid_selection)
    {
        // Capture ranking keys before reset_state()/composition advance clears the
        // input sequence. CandidateDatabaseKey() consults get_pinyin_sequence(),
        // and for single-code lists (e.g. "n") it must keep item.pinyin ("na"/"nv")
        // rather than falling back to the one-letter context key.
        const auto ranking_keys = RankingKeysForCandidate(curWordItem);
        const std::string ranking_context_key = ranking_keys.first;
        const std::string ranking_entry_key = ranking_keys.second;
        // Server 直接编排选词与异步调频，不经过 InputSession::learn_candidate。只对已经存在于
        // 词典中的候选确认：云/AI/整句首次落库不在同一事件里被误算成第二次使用。
        const bool can_confirm_temporary_word =
            is_dictionary_row_source(curWordItem.source) &&
            (curWordItem.scheme == SchemeType::Quanpin || curWordItem.scheme == SchemeType::Shuangpin) &&
            !curWordItem.canonical_pinyin.empty();
        // 繁体写法记录的判定条件，同样要在组合推进之前取。
        const FanyImeIpc::VariantChoiceScope variant_choice_scope = CurrentVariantChoiceScope(curWordItem);
        // First-page first slot is already the default commit; space/mouse/digit
        // should only learn when the user picked something else.
        const auto &selection_items =
            page_choice ? *page_choice->page->items : typing::Session().candidate_list().ui.items;
        const bool original_row_first =
            !selection_items.empty() && FanyImeIpc::IsOriginalInputCandidate(selection_items.front());
        const bool is_first_page_first =
            FanyImeIpc::IsFirstPageFirstBehindOriginalRow(original_row_first, page_index, index);
        // 句中辅助码筛过的候选页不能当调频的参照：选中的词在这一页里往往已经排第一，而用户下次
        // 不敲辅助码时看到的是没筛过的那份排序。改用去掉约束后的候选给它挪位置，所以选的是第一个
        // 也照样调（空格、数字键、鼠标点选都走这里）。要在推进组合之前取，推进后输入串就短了。
        std::vector<WordItem> mid_sentence_ranking_candidates;
        if (is_dictionary_row_source(curWordItem.source) && typing::Session().Engine()->has_mid_sentence_helpcode())
        {
            mid_sentence_ranking_candidates = typing::Session().Engine()->candidates_without_mid_sentence_helpcode();
        }
        const bool mid_sentence_ranking = !mid_sentence_ranking_candidates.empty();
        // 日文与注音候选均不写入拼音词库（msime.db）：日文键是罗马音，注音读只读的 msime-zhuyin.db
        // （初版 kNoMutation），写入拼音日志会在升级回放时污染中文拼音词库（#869）。
        const bool japanese_candidate = curWordItem.scheme == SchemeType::JapaneseRomaji;
        const bool readonly_scheme_candidate = japanese_candidate || curWordItem.scheme == SchemeType::Zhuyin;
        // 字母词（T恤）也不调频：拼音分表里没有它的行，调频改不到，只会白记选择计数（#1340）。
        // 长词前缀补全（#1343）的键比首选长，和同页候选不是一个读音，不按排位挪位置，选中时只在它自己的
        // 键下加权（见下面 EnqueueBumpPinyinWeightTask）。
        bool needs_ranking_update = !readonly_scheme_candidate && !curWordItem.latin_word &&
                                    !curWordItem.prefix_completion && (mid_sentence_ranking || !is_first_page_first);
        isNeedUpdateWeight = can_confirm_temporary_word || needs_ranking_update;
        if (!readonly_scheme_candidate && curWordItem.prefix_completion && !curWordItem.canonical_pinyin.empty())
        {
            SessionOutlets().learning.EnqueueBumpPinyinWeightTask(curWordItem.canonical_pinyin, curWordItem.word,
                                                                  client_id, activation_epoch);
        }
        // 首词命中率（任务 10-14-stats-first-word-hit-rate）：所有真正上屏的中文候选提交在这里
        // 计一次分母，首选（第 1 页第 1 位，即 is_first_page_first）同时 +1 分子。英文模式、
        // 临时日语与合成候选（表情/颜文字/日期格式/U 模式/译文页）按 CountsTowardFirstWordSelection
        // 的 source 门排除；普通路径的「造词中间段」这次键不上屏，在下面 isNeedCreateWord 判定后
        // 才记账，避免多算未上屏的段。
        // 五笔四码唯一自动上屏由调用方关掉 count_first_word：那一刻码表只有一个候选，用户没有做选择，
        // 计进去只会把命中率抬向 100%。
        const bool counts_toward_first_word = count_first_word && !typing::Session().english_input_mode() &&
                                              !japanese_candidate &&
                                              MsimeStats::CountsTowardFirstWordSelection(curWordItem);
        // 造词是分段选的：只要前面有一段没选首位，整次上屏就不算命中，否则最后一段（剩余部分
        // 通常排第一）会把排序失败的提交记成命中。
        const bool was_creating_word_before_selection = typing::Session().composition().creating_word.active;
        const bool prior_segments_first =
            !was_creating_word_before_selection || typing::Session().composition().creating_word.all_segments_first;
        const bool first_word_hit = is_first_page_first && prior_segments_first;
        if (japanese_candidate && !is_first_page_first &&
            GetConfiguredFrequencyAdjustment().japanese_mode != "disabled")
            SessionOutlets().learning.EnqueueAdjustCandidateRankingTask(
                false, false, ranking_context_key, ranking_entry_key, curWordItem.word, client_id, activation_epoch, {},
                false, true, &selection_items, true);
        LearnQuickPhraseOrder(curWordItem, absolute_index, selection_items, client_id, activation_epoch);
        LearnEnglishSlot(curWordItem, absolute_index, selection_items, client_id, activation_epoch);
        typing::Session().candidate_list().ui.selected_text = selected_page_word;
        std::string curWord = curWordItem.word;
        // 这一段上屏或接进造词的文字，与候选窗上显示的一致；要在推进组合、重建候选之前取。
        const std::string curOutputText = CandidateOutputText(curWordItem);
        const FanyImeIpc::ChosenText curChosen = FanyImeIpc::ChosenTextOf(curWord, curOutputText, FirstSpellingOfText);
        const std::string curCharacterSet = ShownCandidateCharacterSet();
        std::string curWordPinyin = curWordItem.pinyin;
        // 日语假名可能只覆盖已完成的音节，和词典候选一起推进，保留尚未转换的后缀。
        if (is_synthesized_source(curWordItem.source) &&
            !(curWordItem.source == CandidateSource::Generated && japanese_candidate))
        {
            const FanyImeIpc::ChosenText prefix_chosen = CreatingWordChosenText();
            // 中英文间加空格：造词前缀接英文词（「我用」+「Python」）是同一次上屏，交界只有这里看得见；
            // 这段文字和文档前后的交界由 TSF 读文档补。
            const std::string committed_text = FanyImeIpc::CommitTextAfterCreatingWordPrefixSpaced(
                prefix_chosen, curChosen, IsRadicalCandidateListActive(),
                GetConfiguredChineseAsciiSpacing() && FanyImeIpc::SchemeAllowsChineseAsciiSpacing(curWordItem.scheme),
                FirstSpellingOfText);
            typing::Session().candidate_list().ui.selected_text = string_to_wstring(committed_text);
            if (curWordItem.source == CandidateSource::QuickPhrase &&
                SessionOutlets().reply.ClientNegotiatedVerbatimCandidate(client_id))
            {
                // 快捷短语是用户写好的原样文本，通知 TSF 不要做全半角转换。
                reply.type = Global::DataFromServerMsgType::NormalVerbatim;
            }
            // 英文候选模式：空格、数字键、鼠标上屏的英文词后面补一个空格，接着就能打下一个词。
            // 回车（原文上屏）和标点（带标点上屏）不经过这里，不受影响。
            if (typing::Session().english_input_mode() && GetConfiguredEnglishCommitWithSpace() &&
                (is_space || is_digit_selection || is_direct_selection) &&
                (curWordItem.source == CandidateSource::EnglishDictionary ||
                 curWordItem.source == CandidateSource::Generated) &&
                prefix_chosen.word.empty() && EnglishIme::ShouldAppendCommitSpace(committed_text))
            {
                typing::Session().candidate_list().ui.selected_text += L' ';
            }
            // 整句候选走的是这条提前返回的捷径，到不了下面 creating_word 的收尾逻辑，
            // 因此造好的词必须在这里落库，否则前缀 + 整句只上屏、学不到。没有前缀时
            // 整句自己就是要落库的那条词：它在词库里没有行，下面的调频改不到它。
            // 拼音两段都是 canonical quanpin（creating_word.pinyin 由
            // append_canonical_pinyin 累积，lattice 候选的 canonical_pinyin 是整句 key），
            // 直接按 '\'' 拼接即可；音节数与汉字数是否匹配由
            // create_word_from_canonical_pinyin 自行校验，不匹配时安全地拒绝入库。
            if (!readonly_scheme_candidate &&
                FanyImeIpc::ShouldStoreEarlyReturnPhrase(
                    curWordItem.source, typing::Session().composition().creating_word.active,
                    typing::Session().composition().creating_word.pinyin, curWordItem.canonical_pinyin))
            {
                const FanyImeIpc::EarlyReturnPhrase phrase =
                    FanyImeIpc::EarlyReturnPhraseToStore(typing::Session().composition().creating_word.pinyin,
                                                         prefix_chosen, curWordItem.canonical_pinyin, curChosen);
                // 这里异步处理，不然有可能会阻塞住 TSF 端读取 pipe 导致超时
                SessionOutlets().learning.EnqueueStoreUserPhraseTask(phrase.pinyin, phrase.word,
                                                                     /*pinyin_is_canonical=*/true);
                // 前缀接上这条候选上屏时，按上屏的整串写法改写法记录。
                if (typing::Session().composition().creating_word.active)
                {
                    const auto &creating_word = typing::Session().composition().creating_word;
                    const FanyImeIpc::ComposedWordSegments segments{
                        FanyImeIpc::SameCharacterSetAfterSegment(creating_word.all_segments_same_character_set,
                                                                 creating_word.first_segment_character_set,
                                                                 curCharacterSet),
                        prefix_chosen.first_spellings && curChosen.first_spellings};
                    SessionOutlets().learning.EnqueueRememberOrForgetComposedTraditionalVariant(
                        variant_choice_scope, segments, phrase.pinyin, phrase.word, committed_text);
                }
            }
            // 同理，这条捷径也到不了下面的 AI 上下文累积。造词前缀在它自己被选中的那次
            // ProcessSelectionKey 里已经追加过了，这里只补本次提交的这一段。
            AppendAiContext(curWord);
            if (curWordItem.source == CandidateSource::EnglishDictionary && isNeedUpdateWeight)
            {
                SessionOutlets().learning.EnqueueAdjustCandidateRankingTask(
                    /*english=*/true, /*wubi=*/false, EnglishRankingContextKey(), curWordItem.pinyin, curWordItem.word,
                    client_id, activation_epoch, "", false, true);
            }
            // 日期时间按格式调频：Shift+T 模式、日期页和混输选中哪种格式，都往同一份顺序里记。
            // 已经排在首位的格式由引擎侧直接跳过，所以这里不看 isNeedUpdateWeight。
            if (curWordItem.source == CandidateSource::DateTime)
            {
                SessionOutlets().learning.EnqueueLearnDateTimeOrderTask(curWordItem.pinyin, client_id,
                                                                        activation_epoch);
            }
            UpdateCloudInput("");
            UpdateEnglishInput("");
            UpdateMixedInput({});
            typing::Session().Engine()->reset_state();
            typing::Session().engine_sessions().LeaveTemporary();
            typing::Session().composition().Reset();
            if (counts_toward_first_word)
            {
                SessionOutlets().learning.RecordCandidateSelection(first_word_hit);
            }
            return reply;
        }
        std::string cloudCommittedPinyin;
        bool cloudCommittedPinyinIsCanonical = false;
        std::string aiCommittedPinyin;
        bool aiCommittedPinyinIsCanonical = false;
        if (curWordItem.source == CandidateSource::CloudSuggestion)
        {
            if (!curWordItem.canonical_pinyin.empty())
            {
                cloudCommittedPinyin = curWordItem.canonical_pinyin;
                cloudCommittedPinyinIsCanonical = true;
            }
            else if (typing::Session().Engine()->is_all_complete_pure_pinyin())
            {
                // 与 AI 联想同一个坑：committed_pinyin 走的是 normalized_input，丢掉了音节
                // 边界，create_word 会用贪心的 "correction" 切分重新断句，qi'e'huan 落成
                // qie'huan，音节数与字数对不上、do_validate 静默失败而不入库。整串是完整
                // 拼音时改用带撇号的 normalized_segmentation 作 canonical 键，按用户实际断句
                // 落库。简拼 / 带 helpcode 等非完整拼音的云候选仍走原来的 committed_pinyin
                // 路径（见下面的 else），避免回归。
                cloudCommittedPinyin = typing::Session().Engine()->get_pinyin_segmentation();
                cloudCommittedPinyinIsCanonical = true;
            }
            else
            {
                cloudCommittedPinyin = typing::Session().Engine()->get_cloud_query_state().committed_pinyin;
            }
        }
        if (curWordItem.source == CandidateSource::AiSuggestion)
        {
            if (typing::Session().Engine()->is_all_complete_pure_pinyin())
            {
                if (!curWordItem.canonical_pinyin.empty())
                {
                    aiCommittedPinyin = curWordItem.canonical_pinyin;
                    aiCommittedPinyinIsCanonical = true;
                }
                else
                {
                    // AI 候选自己不带 canonical_pinyin。committed_pinyin 走的是
                    // normalized_input，那串已经去掉了音节边界（见 quanpin_scheme 里
                    // 只往 normalized_input 里塞非撇号字符），create_word 会用贪心的
                    // "correction" 切分重新断句：qi'e'huan 落成 qie'huan，音节数与字数
                    // 对不上，do_validate 直接判失败、静默不入库，于是用户再打同样的音
                    // 时这条 AI 联想仍然要靠现场猜。这里改用带撇号的 normalized_segmentation
                    // （即屏幕上的分段，is_all_complete_pure_pinyin 已保证它整串是完整音节）
                    // 作 canonical 键，create_word_from_canonical_pinyin 按撇号 split、不再
                    // 重新贪心断句，用户实际选的那条读音就能正确落库。
                    aiCommittedPinyin = typing::Session().Engine()->get_pinyin_segmentation();
                    aiCommittedPinyinIsCanonical = true;
                }
            }
            isNeedUpdateWeight = false;
        }
        // 这次选择之前是否已经在造词。下面的造词收尾会清掉这个标志，之后就问不出来了。
        const bool was_creating_word = typing::Session().composition().creating_word.active;
        // R5 前缀选词：候选来自光标前缀时，advance 消耗的正是前缀本身，剩余 raw 就是
        // 后缀。必须在 advance 之前判定（advance 会缩短 raw）；结算把会话光标复位为
        // 「后缀整串转换」（nullopt），组合态光标归后缀首，之后由编辑键按新光标重新
        // 接管前缀语义。该状态只可能由门控内的编辑键产生（未协商/UILess 的光标从不
        // 进会话），因此无需重复门控。云/英文/表情等特殊候选在上方提前返回，不会进入
        // 这里。
        // 用户眼前这一页的身份也取在 advance 之前：撤销重建的页面只有前缀一致时才
        // 装着同一批候选，记录的位置才有意义。
        const std::string selection_page_prefix = FanyImeIpc::NormalizeCandidatePagePrefix(
            typing::Session().Engine()->get_pinyin_sequence_with_cases(), typing::Session().Engine()->prefix_end());
        const bool caret_prefix_selection = typing::Session().Engine()->prefix_end() <
                                            typing::Session().Engine()->get_pinyin_sequence_with_cases().size();
        auto selection_transition = typing::Session().Engine()->advance_composition_after_selection(
            curWordPinyin, curWord, curWordItem.canonical_pinyin, curWordItem.scheme);
        if (caret_prefix_selection)
        {
            typing::Session().Engine()->set_caret(std::nullopt);
            typing::Session().Engine()->recompute_candidates();
            typing::Session().composition().caret_position = 0;
        }
        else if (!selection_transition.consumed_terminal_helpcode_with_cases.empty())
        {
            typing::Session().composition().caret_position =
                typing::Session().Engine()->get_pinyin_sequence_with_cases().size();
        }
        // A cloud suggestion is an already-composed result returned for the
        // current query.  It must commit as one candidate even when the
        // returned query spelling is shorter than the raw input (for example
        // with an abbreviation or an active help-code suffix).  Treating it
        // like an ordinary partial candidate enters word-creation mode, while
        // the cloud branch below still persists the selected word.
        const bool isNeedCreateWord =
            FanyImeIpc::ShouldEnterCreatingWord(curWordItem.source, selection_transition.continues_composition);
        if (isNeedCreateWord)
        { /* 候选只消耗了输入的一部分，继续使用剩余输入造词。完整拼音和简拼均可进入。 */
            // Snapshot the state the user is leaving before this selection
            // overwrites it. The engine's current raw cannot serve as the
            // snapshot: it still contains the remaining suffix, which the user
            // may delete before asking to retract this segment. The picked
            // candidate position travels with it, together with the page prefix
            // it was recorded on, so a retraction can put that item back under
            // the highlight.
            typing::Session().composition().push_selection_snapshot(
                selection_transition.consumed_raw_input_with_cases, static_cast<int>(absolute_index),
                selection_page_prefix, selection_transition.consumed_terminal_helpcode_with_cases);
            /* 打开造词开关 */
            typing::Session().composition().creating_word.active = true;
            typing::Session().composition().creating_word.all_segments_first = first_word_hit;
            if (!typing::Session().composition().japanese_script_reading.empty() &&
                !selection_transition.consumed_raw_input_with_cases.empty())
            {
                // 转换结果后面又选了一段候选：原读音也要把这段消费掉的输入算进去，
                // 之后按 F6-F9 才能整段重新转换。
                typing::Session().composition().japanese_script_reading +=
                    selection_transition.consumed_raw_input_with_cases;
            }
            reply.type = Global::DataFromServerMsgType::NeedToCreateWord;
            typing::Session().composition().segmented_pinyin = selection_transition.current_segmentation_with_cases;
            if (japanese_candidate || typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese))
            {
                const auto suffix_size = typing::Session().Engine()->get_pinyin_sequence_with_cases().size();
                typing::Session().composition().caret_position = caret_prefix_selection ? 0 : suffix_size;
                if (typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese))
                {
                    typing::Session().composition().segmented_pinyin.insert(0, "R");
                    ++typing::Session().composition().caret_position;
                }
            }
            SyncShuangpinPreeditForms();

            PrepareCandidateList(client_id, activation_epoch);
        }

        // 详细处理一下造词的逻辑
        if (typing::Session().composition().creating_word.active)
        {
            /* 造词的时候，不可以更新词频；现存临时词的第二次确认仍然独立生效 */
            needs_ranking_update = false;
            isNeedUpdateWeight = can_confirm_temporary_word;

            const auto creating_word_progress = typing::Session().Engine()->update_creating_word_progress(
                typing::Session().composition().creating_word.pinyin,
                typing::Session().composition().creating_word.word, curWord, selection_transition);
            typing::Session().composition().creating_word.pinyin = creating_word_progress.pinyin;
            typing::Session().composition().creating_word.word = creating_word_progress.word;
            typing::Session().composition().creating_word.output_text += curOutputText;
            // 造词途中切过字形时各段按不同字形显示，整词第一写法只能按一种字形取，会与显示的前缀不同；
            // 这时前缀与上屏都取显示的拼接。
            if (!was_creating_word)
                typing::Session().composition().creating_word.first_segment_character_set = curCharacterSet;
            typing::Session().composition().creating_word.all_segments_same_character_set =
                FanyImeIpc::SameCharacterSetAfterSegment(
                    typing::Session().composition().creating_word.all_segments_same_character_set,
                    typing::Session().composition().creating_word.first_segment_character_set, curCharacterSet);
            typing::Session().composition().creating_word.all_first_spellings =
                typing::Session().composition().creating_word.all_first_spellings && curChosen.first_spellings &&
                curCharacterSet == typing::Session().composition().creating_word.first_segment_character_set;
            typing::Session().composition().creating_word.prefix_text =
                FanyImeIpc::ChosenTextForOutput(CreatingWordChosenText(), FirstSpellingOfText);
            typing::Session().composition().creating_word.preedit = creating_word_progress.preedit;
            /* 更新一下中间态的造词时 tsf 端所需的数据 */
            typing::Session().candidate_list().ui.selected_text = BuildCreateWordPipePayloadWithCaret(
                SessionOutlets().reply.ClientNegotiatedCompositionRestore(client_id),
                (typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) && isNeedCreateWord
                     ? "R"
                     : "") +
                    typing::Session().Engine()->get_pinyin_sequence_with_cases(),
                typing::Session().composition().creating_word.prefix_text);
            if (creating_word_progress.completed)
            { /* 最终的造词 */
#ifdef FANY_DEBUG
                (void)0;
#endif

                /* 更新一下被选中的候选项 */
                typing::Session().candidate_list().ui.selected_text =
                    string_to_wstring(typing::Session().composition().creating_word.prefix_text);

                if (creating_word_progress.can_store && !readonly_scheme_candidate)
                {
                    // 这里异步处理，不然有可能会阻塞住 TSF 端读取 pipe 导致超时
                    SessionOutlets().learning.EnqueueStoreUserPhraseTask(
                        typing::Session().composition().creating_word.pinyin,
                        typing::Session().composition().creating_word.word,
                        /*pinyin_is_canonical=*/true, /*permanent=*/true);
                }
                if (!readonly_scheme_candidate)
                {
                    const auto &creating_word = typing::Session().composition().creating_word;
                    SessionOutlets().learning.EnqueueRememberOrForgetComposedTraditionalVariant(
                        variant_choice_scope,
                        {creating_word.all_segments_same_character_set, creating_word.all_first_spellings},
                        creating_word_progress.can_store ? creating_word.pinyin : std::string(), creating_word.word,
                        creating_word.prefix_text);
                }

                /* 清理 */
                typing::Session().composition().clear_creating_word();
            }
        }

        // Google 解码器那条整句（Fallback）不在上面提前返回的名单里，走的是这条普通路径，
        // 但它和词格整句一样是猜出来的：词库里没有它那一行，下面 isNeedUpdateWeight 要改的
        // 行根本不存在。所以它独立上屏时也要落库。接在造词前缀后面的那种由上面的造词收尾
        // 负责（creating_word_progress.can_store），这里不重复存。
        if (!readonly_scheme_candidate && !isNeedCreateWord && !was_creating_word &&
            FanyImeIpc::ShouldStoreStandaloneSentence(curWordItem.source, curWordItem.canonical_pinyin))
        {
            SessionOutlets().learning.EnqueueStoreUserPhraseTask(curWordItem.canonical_pinyin, curWord,
                                                                 /*pinyin_is_canonical=*/true);
        }

        // 看看云联想出来的词是否需要被插入到数据库
        if (curWordItem.source == CandidateSource::CloudSuggestion && !cloudCommittedPinyin.empty())
        {
            if (!readonly_scheme_candidate)
                SessionOutlets().learning.EnqueueStoreUserPhraseTask(cloudCommittedPinyin, curWord,
                                                                     cloudCommittedPinyinIsCanonical);
        }
        // AI 候选可能是繁体原文；落库和 AI 上下文共用 SimplifiedAiCandidateText 的结果，
        // 其余候选的 curWord 本来就是简体底词。
        const std::string learnedWord =
            curWordItem.source == CandidateSource::AiSuggestion
                ? FanyImeIpc::SimplifiedAiCandidateText(curWord, GetConfiguredCharacterSet(),
                                                        ChineseConverter::ToSimplified, ChineseConverter::ToTraditional)
                : curWord;
        if (curWordItem.source == CandidateSource::AiSuggestion && !aiCommittedPinyin.empty())
        {
            SessionOutlets().learning.EnqueueStoreUserPhraseTask(aiCommittedPinyin, learnedWord,
                                                                 aiCommittedPinyinIsCanonical);
        }

        AppendAiContext(learnedWord);

        if (!isNeedCreateWord)
        {
            typing::Session().Engine()->reset_state();
            typing::Session().engine_sessions().LeaveTemporary();
            typing::Session().composition().EndAfterCommit();
            // 这次键的结算真正上屏（普通段、造词完成段、四码自动上屏与顶字的推送提交都汇到这里），
            // 按用户决策记首词命中的分子/分母；造词中间段走 else 分支，不计。
            if (counts_toward_first_word)
            {
                SessionOutlets().learning.RecordCandidateSelection(first_word_hit);
            }
        }
        else
        {
            // 组合继续时同步剩余 raw。HandleImeKey 在选词之前就写过它，不同步的话下一次
            // 编辑键里「raw 变了且 caret==0 → 光标移到串尾」的判定会误触发：前缀选词后
            // caret 已按造词帧的 caret 字段归 0，DLL 光标停在后缀首，Server 却跳到串尾，
            // 之后的插入与移动两侧分叉。
            typing::Session().composition().raw_input_with_cases =
                (typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) ? "R" : "") +
                typing::Session().Engine()->get_pinyin_sequence_with_cases();
            /* TODO: 这里到 main 线程的时候，可能下面的那个清理状态的操作已经执行了，因此，这里可能会导致 string
             * 越界的问题 */
            RequestShowCandidateWindow();
            PushUiLessCandidatesToOwner();
        }

        // 普通选词（不在造词里）选了这组不排第一的写法时记下它；造词的写法在上面按整词记。
        if (!isNeedCreateWord && !was_creating_word)
        {
            SessionOutlets().learning.EnqueueRememberOrForgetSelectedTraditionalVariant(variant_choice_scope,
                                                                                        curWordItem);
        }

        // 中英文间加空格的「词条内部也加空格」：只动真正上屏的这段（造词中间帧的 selected_text 是管道载荷）。
        // 学习、落库与 AI 上下文在上面都已经用原词做完，这里改的只是上屏文字。
        if (!isNeedCreateWord)
        {
            const std::string committed = wstring_to_string(typing::Session().candidate_list().ui.selected_text);
            const std::string spaced = FanyImeIpc::ApplySpacingWithinCommittedWord(
                committed, GetConfiguredChineseAsciiSpacing(), GetConfiguredChineseAsciiSpacingWithinWord(),
                curWordItem.scheme, curWordItem.source);
            if (spaced != committed)
                typing::Session().candidate_list().ui.selected_text = string_to_wstring(spaced);
        }

        if (isNeedUpdateWeight)
        {
            // Written on the dictionary writer thread, off the keystroke path. Once the write
            // changes the order, the worker drops its candidate cache and the next lookup sees
            // the new order; a lookup that lands before the write finishes still shows the old
            // one.
            SessionOutlets().learning.EnqueueAdjustCandidateRankingTask(
                /*english=*/false, /*wubi=*/curWordItem.scheme == SchemeType::Wubi, ranking_context_key,
                ranking_entry_key, curWord, client_id, activation_epoch, curWordItem.canonical_pinyin,
                can_confirm_temporary_word, needs_ranking_update,
                mid_sentence_ranking ? &mid_sentence_ranking_candidates : nullptr);
        }
    }
    else
    {
        typing::Session().candidate_list().ui.selected_text = L"OutofRange";
        reply.type = Global::DataFromServerMsgType::OutofRange;
        // With the raw spelling gone, the only composition text left is the
        // accumulated word, and TSF's empty-buffer finalize commits exactly that
        // text. So an out-of-range selection here really ends the composition:
        // drop the creating-word state instead of leaving one that the next key
        // would resurrect as a duplicate preedit prefix.
        if (typing::Session().composition().creating_word.active &&
            typing::Session().Engine()->get_pinyin_sequence_with_cases().empty())
        {
            ClearState();
        }
    }
    return reply;
}
} // namespace FanyNamedPipe

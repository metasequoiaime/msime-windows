#pragma once

// event_listener*.cpp 之间共享的内部声明：拆分前同在 event_listener.cpp 里、现在跨文件使用的状态、类型与函数。
// 生产代码只给 server/src/ipc/event_listener*.cpp 包含；另允许覆盖任务分级纯策略的
// server/tests/src/test_task_classes.cpp 包含，其余地方不要引用。

#include <Windows.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "ipc.h"
#include "ipc/async_request_origin.h"
#include "ipc/candidate_pages.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/event_listener_task_class.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "ipc/event_listener.h"
#include "ipc/traditional_variant_choice_policy.h"
#include "engine/contracts/v_mode_input.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "window/caret_state_indicator_policy.h"

// IPC logging is compiled out. The macros still have to *mention* their arguments, otherwise every
// parameter of the log helpers below is unreferenced (C4100). sizeof keeps the arguments in an
// unevaluated context, so nothing is computed and no side effect runs — only the name is used.
template <typename... Args> int FanyIpcDiscardLogArgs(const Args &...);
#define FANY_IPC_LOG_RAW(message) ((void)sizeof(FanyIpcDiscardLogArgs(message)))
#define FANY_IPC_LOGW(message) ((void)sizeof(FanyIpcDiscardLogArgs(message)))
#define FANY_IPC_LOGF(...) ((void)sizeof(FanyIpcDiscardLogArgs(__VA_ARGS__)))

namespace event_listener_detail
{
void ClearJevSelection();
void RefreshJevSelection();
const std::string &JevSelectionWord();
// 上一次混输回包合进 ui.items 时对应的输入（带大小写的完整串）。emoji、颜文字、符号、日期时间这些行
// 只活在 ui.items 里，同一输入的重建要靠它判断能不能原样带过去。
const std::string &MixedRowsInput();
using AsyncRequestOrigin = FanyImeIpc::AsyncRequestOrigin;

extern bool g_quick_phrase_triggered;
extern bool g_radical_mode_triggered;
extern bool g_date_time_mode_triggered;
extern bool g_emoji_mode_triggered;
extern bool g_kaomoji_mode_triggered;
extern bool g_symbol_mode_triggered;
extern bool g_jianpin_mode_triggered;
extern bool g_y_mode_triggered;
extern bool g_r_mode_triggered;
extern std::shared_ptr<IInputSession> g_r_mode_original_session;
// The other native language's session, parked by a language cycle so switching
// back neither rebuilds the engine nor reopens msime.db on the key path. Worker
// thread only, like g_inputSession; a task that recreates the session from
// config drops it, since a scheme or profile change makes it stale.
extern std::shared_ptr<IInputSession> g_language_cycle_parked_session;
extern bool g_english_input_mode;
// Glosses are a cache keyed by TranslationIdentity, not the current page's
// results: the next keystroke's page mostly repeats the same words, and
// rebuilding it without their glosses first shrank every row, then grew it back
// once the lookup answered. Bounded like the cloud cache, and dropped whenever
// the provider set changes (the target language is already in the identity).
constexpr size_t kMaxCandidateTranslationGlosses = 2048;
struct CandidateTranslationGloss
{
    std::string text;
    // english.db glosses use ", " between synonyms of one sense; a cloud gloss is
    // a sentence whose commas are punctuation, so only dictionary glosses may be
    // trimmed at them.
    bool from_dictionary = false;
};
extern std::unordered_map<std::string, CandidateTranslationGloss> g_candidate_translation_glosses;
extern std::string g_candidate_translation_signature;
// 候选旁的音标（english.db 的 en_ipa），按小写词或短语缓存；查过但没有的存空串，不再请求。工作线程独用。
constexpr size_t kMaxCandidatePhonetics = 2048;
extern std::unordered_map<std::string, std::string> g_candidate_phonetics;
// 最近一次发出的音标请求：答复回来之前组页不重复请求同一批。
extern std::string g_candidate_phonetics_request;
extern bool g_translation_candidates_active;
// 日期页：选中混输里的「📅日期」入口后，候选框换成整组日期时间格式。和译文页一样不动输入串，
// 两者互斥，共用下面这份保存的候选与页码，退出时原样放回。
extern bool g_date_time_page_active;
extern std::string g_date_time_page_keyword;
extern std::vector<WordItem> g_translation_saved_items;
extern int g_translation_saved_page_index;
extern int g_translation_saved_selected_index;
extern bool g_translation_saved_selection_started;
extern bool g_dedicated_english_answer_pending;
extern int g_authoritative_cn_mode;

// 英文候选译成 translation.english_target_language，中文候选译成 tencent_tmt.target_language。
std::string TranslationTargetLanguage(EnglishIme::TranslationDirection direction);
std::string TranslationIdentity(const EnglishIme::TranslationQuery &query);
// 英文候选（英文候选模式与中文里混输的英文）和中文候选的译文各有开关。
bool CandidateTranslationsEnabledFor(EnglishIme::TranslationDirection direction);
bool AnyCandidateTranslationsEnabled();
// 译文页或日期页正占着候选框：items 不是这次输入的候选，异步结果不能往里合并，也不能按会话扩展。
bool IsCandidateSubPageActive();
// 把界面线程记下的鼠标操作落到 candidate_ui.selection_started。工作线程每取一个任务先调一次，
// 这样排在鼠标操作之前入队的异步结果也看得到它。
void LatchCandidateUiInteraction();
// 异步候选（云、AI、英文、混输、重排）能否改动当前列表：子页占着或用户已开始选词时都不行。
bool CanMergeAsyncCandidates();
bool IsUiLessMode();
void ApplyUiLessFromPacket(const FanyImeNamedpipeData &pipe_data);
void RequestShowCandidateWindow();
void HideCandidateWindowAndDropItems();
bool IsQuickPhraseCompositionActive(const std::string &raw);
// U 模式（部件拆字反查）：Shift+U 的唤醒标记仍在，且输入串以大写 U 开头。U 之后的字符不看。
bool IsRadicalCompositionActive(const std::string &raw);
bool IsDateTimeCompositionActive(const std::string &raw);
bool IsEmojiCompositionActive(const std::string &raw);
bool IsKaomojiCompositionActive(const std::string &raw);
// S 模式（符号快捷输入）：唤醒键 S 之后是一串字母编码。
bool IsSymbolCompositionActive(const std::string &raw);
bool IsJianpinCompositionActive(const std::string &raw);
bool IsYModeCompositionActive(const std::string &raw);
bool IsYModeInput(const std::string &raw);
// 当前方案下哪个前缀开启 V 模式，和发给 TSF 的 VModeChanged 是同一个值。
FanyImeVModeInput::Trigger CurrentVModeTrigger();
bool IsVModeCompositionActive(const std::string &raw);
void ClearSpecialModeTriggers();
bool IsSpecialModeCompositionActive(const std::string &raw);
// 五笔会话里属于 T/V 模式的串：交给引擎时标成字面输入，原样保留、不查码表、不算完整四码。
bool IsWubiLiteralComposition(const std::string &raw);

void PublishCandidateUiOwner(uint64_t client_id, uint64_t activation_epoch);
FanyImeIpc::CandidateUiOwner SnapshotCandidateUiOwner();
bool CandidateUiOwnerIsCurrent(const FanyImeIpc::CandidateUiOwner &owner);
void PublishStatusSnapshotValue(int packed_state);
void SetEnglishInputMode(bool enabled);
void RememberClientStatusSnapshot(uint64_t client_id, int packed_state);
void ForgetClientStatusSnapshot(uint64_t client_id);
int RecallClientStatusSnapshot(uint64_t client_id);
void PostCaretStateBadge(FanyImeUi::CaretStateBadge badge, int x, int y);

void UpdateCloudInput(const std::string &input, uint64_t client_id = 0, uint64_t activation_epoch = 0);
void UpdateEnglishInput(const std::string &input, uint64_t client_id = 0, uint64_t activation_epoch = 0,
                        bool dedicated_mode = false);
// 混输（英文、emoji、颜文字、日期时间）的查询请求；request.input 为空表示取消。
void UpdateMixedInput(MixedCandidates::Request request, uint64_t client_id = 0, uint64_t activation_epoch = 0);
void UpdateAiInput(const std::string &identity, uint64_t client_id = 0, uint64_t activation_epoch = 0);
AsyncRequestOrigin FindCloudRequestOrigin(const std::string &input, uint64_t generation);
AsyncRequestOrigin FindEnglishRequestOrigin(const std::string &input, uint64_t generation);
AsyncRequestOrigin FindMixedRequestOrigin(const std::string &input, uint64_t generation);
AsyncRequestOrigin FindAiRequestOrigin(const std::string &input, uint64_t generation);
// 不属于当前候选列表的文字的输出形式：繁体字符集下做简转繁，日语方案原样输出。这类文字有只有一条译义时
// 直接上屏的那条译义、AI 上下文、按键原串。当前候选列表里的某条候选（含译文页上列出的译义）不要用它，
// 用 CandidateOutputText；造词前缀用 creating_word.prefix_text。
std::string CandidateTextForOutput(const std::string &text);
// 当前候选列表是 U 模式（部件拆字）的结果：唤醒标记仍在、输入串以大写 U 开头，且不在译文页上。
// 组合一旦被 reset_state 或 ClearSpecialModeTriggers 清掉就回 false，要在清之前判。
bool IsRadicalCandidateListActive();
// 当前显示的候选用的字形（"traditional" 或 "simplified"）：主列表是组页时记下的（CandidateListCharacterSet），
// 译文页、日期页是当前配置。显示、上屏以及与显示文字比较的第一写法都按它取。只在任务线程上调用。
// 选词时要在推进组合、为下一段重新组页之前取，之后读到的是下一张列表的字形。
const std::string &ShownCandidateCharacterSet();
// 当前候选列表里一条候选的显示与上屏文字，字形取 ShownCandidateCharacterSet。
// 不做简转繁时（简体、日语方案、U 模式拆字结果）是 word；繁体时是展开填的写法，没展开的候选转成繁体。
// 同一条候选的显示文字与上屏文字都要取自这里，两者才一致。要在 reset_state 之前取，理由同
// IsRadicalCandidateListActive。只在任务线程上调用。
std::string CandidateOutputText(const WordItem &item);
// 按当前候选列表组页时的字形把候选展开成每种写法一项（规则见 FanyImeIpc::ExpandTraditionalVariants）；
// 不做简转繁时原样返回。
std::vector<WordItem> WithTraditionalVariants(std::vector<WordItem> items);
// 同 WithTraditionalVariants，字形取 character_set（"traditional" 或 "simplified"），不读配置。
std::vector<WordItem> WithTraditionalVariantsFor(std::vector<WordItem> items, const std::string &character_set);
// 在每组写法只占一项的列表上做 reorder（apply_fixed_positions、place_quick_phrases 这类按 word 删插的
// 重排），再按组页时的字形重新展开（规则见 FanyImeIpc::ReorderAsOneItemPerWord）。items 可以是已展开的
// ui.items；不做简转繁时等于直接 reorder(items)。
void ReorderCandidatesAsOneItemPerWord(std::vector<WordItem> &items,
                                       const std::function<void(std::vector<WordItem> &)> &reorder);
// 当前候选列表组页时的字形、方案、U 模式拆字列表状态与繁体写法地区，交给 FanyImeIpc 里填写法与判定
// 异步插入的纯函数。
FanyImeIpc::CandidateSpellingSettings CandidateListSpellingSettings();
// 当前候选列表是按繁体组的页时，给一条要插进列表的云或 AI 候选填上排序后的第一写法；否则原样返回
// （规则见 FanyImeIpc::WithFirstTraditionalSpellingOf）。
WordItem WithFirstTraditionalSpelling(WordItem item);
// 一段简体文字整串的第一写法：ShownCandidateCharacterSet 是繁体（非日语方案）时取排序后的第一种写法，
// 否则原样返回。不看 U 模式：造词前缀不来自拆字结果。
std::string FirstSpellingOfText(const std::string &text);
// 一段简体文字整串按当前地区排序（不计写法记录）的第一种繁体写法，不看字形设置；没有写法时原样返回。
std::string RegionalFirstSpellingOfText(const std::string &text);
// 当前造词已选部分（GlobalIme::composition.creating_word）的简体底词、显示文字与第一写法标记。
// ShownCandidateCharacterSet 与第一段选中时不同，第一写法标记为 false，上屏按显示的文字拼接。
FanyImeIpc::ChosenText CreatingWordChosenText();
// 选中 item 这一刻的候选环境，判定要不要读写繁体写法记录（见 FanyImeIpc::RemembersVariantChoices）。
// item 本身是日语候选时按日语方案算。要在 reset_state 之前取，理由同 IsRadicalCandidateListActive。
FanyImeIpc::VariantChoiceScope CurrentVariantChoiceScope(const WordItem &item);
// 每个按键包到达时调用：记下它是否来自密码 / PIN 输入框，并在宿主或焦点会话变化时清空 AI 上下文。
void NoteAiContextKeySource(uint64_t client_id, uint64_t activation_epoch, bool sensitive_field);
void AppendAiContext(const std::string &committed_word);
// current_output_text 是造词前缀的输出文字（creating_word.prefix_text），原样放进管道。
std::wstring BuildCreateWordPipePayload(const std::string &remaining_raw_input_with_cases,
                                        const std::string &current_output_text);
// segmented_pinyin 定下来之后调用：双拼组合时把原串切分和全拼切分记进 GlobalIme::composition，
// 供「双拼显示全拼」使用，其余组合清空。
void SyncShuangpinPreeditForms();

// event_listener_candidates.cpp
void EnsureCandidatePageReady();
std::wstring BuildUiLessCandidatePageW(size_t budget = FanyImePipeLimits::CandidateTextMaxLength);
// 当前页可见候选用于查译文的规范键（与 BuildTranslationQuery 一致：简体底词 / 归一化英文），
// 供 ApplyCandidateTranslations 判断本批译文改动是否落在当前页上；不能拿已做繁简或大小写转换的
// page_words 直接比对。
std::vector<std::string> CurrentPageTranslationKeys();
void RefreshCandidatePageUi(bool show_window);
// 异步来源（混输、重排、云/AI、专用英文、译文）的结果：重新组页并立即请求显示。不设合并窗口、不限帧数，
// 调用方只在可见内容真的变了时才来，内容没变的回包在调用方就返回了。
void RefreshCandidatePageUiAsync();
// 已经静默发布过重建页（PrepareCandidateList）时，异步来源用它请求把那一页画出来。
void RequestShowCandidateWindowDeferred();

// event_listener.cpp — CandidatePages runtime. Worker-thread calls are serialized by the task queue; Painted,
// Gesture and Visibility are the only UI-thread entries.
void PublishCandidatePage(FanyImeIpc::CandidatePage page);
void ShowCandidatePage(FanyImeIpc::CandidatePage page);
void UpdateCandidatePage(FanyImeIpc::CandidatePage page);
bool UpdateCurrentCandidatePage();
void ShowPublishedCandidatePage();
void HideCandidatePages();
void AllowAsyncCandidatePageUpdates();
void BlockAsyncCandidatePageUpdates();
std::optional<FanyImeIpc::CandidateChoice> CommitCandidateSlot(int index_in_page);
std::optional<FanyImeIpc::CandidateChoice> CommitCandidateHighlighted();
std::optional<FanyImeIpc::CandidateChoice> CommitCandidateAt(int index_in_page);
bool HasCandidatePage();
void NoteCandidatePagePainted(std::uint64_t generation, bool visible, int shown_count = -1);
// 最近发布的那一版候选页的代次；还没有发布过时为 0。
std::uint64_t PublishedCandidatePageGeneration();
std::optional<WordItem> ExpandedItem(uint64_t generation, int absolute_index);
void NoteCandidatePageGesture(std::uint64_t generation);
void NoteCandidatePageVisibility(bool visible);

// event_listener_pipes.cpp
void WakeNamedPipeListenersForShutdown();
} // namespace event_listener_detail

namespace FanyNamedPipe
{
enum class PageMoveResult
{
    Unchanged,
    // An expansion filled out the current page; the page index did not move.
    CurrentPageRefilled,
    Moved,
};

// event_listener_candidates.cpp
// 当前候选列表按哪种字形显示（"traditional" 或 "simplified"），PrepareCandidateList 每次组页、
// RespellCandidatesForCharacterSetChange 切换字形时记下；还没组过页时是空串。只在任务线程上调用。
const std::string &CandidateListCharacterSet();
std::string CurrentRankingContextKey();
std::string EnglishRankingContextKey();
// 混输英文槽位：按小写输入记（Y 模式去掉前缀），是英文在候选列表里的下标，上限是首页末位。
std::string EnglishInputKey();
int EnglishSlotMaximum();
FanyImeIpc::EnglishPlacement CurrentEnglishPlacement(const std::vector<WordItem> &items);
// 只判断 ExpandCandidatesKeepingPagePosition 还有没有可能展开出新候选，不改任何状态。
bool CanExpandCandidatesKeepingPagePosition();
bool ExpandCandidatesKeepingPagePosition();
PageMoveResult MoveCandidatePage(int offset);
// 把当前页挪到卷轴展开面板里点中的那个候选所在的页，返回它在页内的下标；核对不上返回 -1。
int MoveToExpandedCandidate(int absolute_index, uint64_t generation);
std::pair<std::string, std::string> RankingKeysForCandidate(const WordItem &item);
// 当前码表版本（input.wubi_schema）对应的调频词库：98、新世纪写自己的表，不能落到 86 表上。
user_dictionary::DictionaryKind ConfiguredWubiDictionaryKind();
// 五笔候选的调频与固定位置上下文：86 是码本身，98、新世纪加版本名前缀（wubi98:code）。
std::string WubiRankingContextKey(const std::string &code);

// event_listener_worker.cpp
void NoteTopCommitPushed(uint64_t client_id, uint64_t activation_epoch);
void EnqueueTask(TaskType type, const FanyImeNamedpipeData &pipeData, uint64_t activation_epoch);
// wubi 指明目标候选来自五笔码表；混输组合里拼音候选写拼音词典、五笔候选写码表，不能按会话方案判断。
// ranking_candidates 为空时按当前候选页排位；句中辅助码组合传去掉约束后的候选。
void EnqueueAdjustCandidateRankingTask(bool english, bool wubi, const std::string &context_key,
                                       const std::string &entry_key, const std::string &word, uint64_t client_id,
                                       uint64_t activation_epoch, const std::string &canonical_pinyin,
                                       bool confirm_temporary_pinyin, bool allow_ranking_fallback,
                                       const std::vector<WordItem> *ranking_candidates = nullptr);
// 长词前缀补全（#1343）选中后的调频：只把它在自己的完整读音 key 下升到组内首位，不按排位挪位置。
void EnqueueBumpPinyinWeightTask(const std::string &key, const std::string &word, uint64_t client_id,
                                 uint64_t activation_epoch);
void EnqueueLearnEnteredEnglishWordTask(const std::string &word);
// 快捷短语组的调频。word 非空：选中了组里的这一条，first_in_group 表示它本来就排在组首；
// word 为空：越过整组选了普通候选，ordinary_rank 是它在普通候选里的名次。
void EnqueueLearnQuickPhraseOrderTask(const std::string &code, const std::string &word, bool first_in_group,
                                      int ordinary_rank, uint64_t client_id, uint64_t activation_epoch);
// 混输英文槽位的调频。selected_index 为空：选中了占槽位的英文（english_index），按名次前移；
// 否则越过了英文选了 selected_index 处的候选，英文后退一位。
void EnqueueLearnEnglishSlotTask(const std::string &code, int english_index, std::optional<int> selected_index,
                                 uint64_t client_id, uint64_t activation_epoch);
// 日期时间格式的调频：选中了 format_id（WordItem::pinyin）那种格式。
void EnqueueLearnDateTimeOrderTask(const std::string &format_id, uint64_t client_id, uint64_t activation_epoch);
// 从用户日志库查繁体写法记录的查询函数。每次调用都在调用线程上查日志库。
const FanyImeIpc::RememberedSpellingLookup &RememberedSpellingFromUserJournal();
// 下面四个函数的 scope 都由调用方在 reset_state 之前取（见 CurrentVariantChoiceScope）。
// 选中 item 之后，按 FanyImeIpc::VariantChoiceForSelection 记下或删掉写法记录。要改时在调用线程上算好改动，
// 交给后台写线程，不等写完就返回：写完之前查到旧记录。写入失败时重试，都失败时记一条诊断日志。没有改动时不入队。
// 只在任务线程上调用。
void EnqueueRememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                       const WordItem &item);
// 造好的词（键 key、简体词 word）以 committed_text 上屏之后，按 FanyImeIpc::VariantChoiceForComposedWord
// 记下或删掉写法记录。写入方式与线程要求同上一个函数：写完之前查到旧记录。
void EnqueueRememberOrForgetComposedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                       const FanyImeIpc::ComposedWordSegments &segments,
                                                       const std::string &key, const std::string &word,
                                                       const std::string &committed_text);
// 置顶或固定 item 之后，按 FanyImeIpc::VariantChoiceForSelection 记下或删掉写法记录。在调用线程上直接写日志库，
// 返回之后再查记录读到的就是改过的样子。
void RememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope, const WordItem &item);
// 删除候选 item 之后，按 FanyImeIpc::VariantChoiceWordToForgetOnDelete 删掉它的底词在所有键下的写法记录。
// 在调用线程上直接写日志库，返回之后再查记录读到的就是改过的样子。
void ForgetTraditionalVariantsOfDeletedCandidate(const FanyImeIpc::VariantChoiceScope &scope, const WordItem &item);

// event_listener_keys.cpp
// 把译文页或日期页换回进入之前的那一屏，进入之后切过字形时按当前字形换写法；都没打开时什么都不做。
void ExitCandidateSubPage();
// 选中「📅日期」入口：候选框换成 keyword 这组的全部格式。查不到格式时返回 false，候选框不动。
bool EnterDateTimeCandidatePage(const std::string &keyword);
// 日期页上置顶、固定位置之后按新顺序重查，页码和高亮位留在原处。
void RebuildDateTimeCandidatePage();
// 工具栏语言按钮：开了中日英循环时和循环热键走同一步，否则仍是中英二态切换。
void HandleToolbarLanguageToggle(bool from_ime_enabled);

// event_listener.cpp
bool SendUiLessCompositionToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);
// UI-less only: tell the candidate owner that its page changed outside a key reply, so the host redraws the list
// that digits and Space now commit from. A no-op for clients that draw nothing themselves.
void PushUiLessCandidatesToOwner();

// 拆分前 event_listener.cpp 里的前置声明，定义分布在各个 event_listener*.cpp。
void PrepareCandidateList(uint64_t client_id, uint64_t activation_epoch);
// Rebuilds the published page when it does not belong to the live composition.
// Returns whether page_words can be used by the commit path.
bool EnsureCandidatePageForComposition(uint64_t client_id, uint64_t activation_epoch);
// 当前候选列表记下的字形与配置不同（组字途中切换了简繁）时，记下当前字形。这张列表组页时按字形展开过写法的，
// 在它上面按当前字形换写法：候选的先后顺序不变；写法全归列表里别的底词的候选（「余」「馀」同在列表时的「馀」）
// 切到繁体时挂在前面的组首上，切回简体时放回组首后面；高亮落在切换前那种写法上，切到简体时带出那种写法，
// 切回繁体时找回它，组里没有它时落在组首，新列表里没有那个底词、高亮越界或每页项数不大于 0 时移到第一页第一项。
// 没展开过写法的列表（V 模式、日期时间等）连同页码与高亮原样不动。然后刷新本页、显示并推给 UI-less 宿主，
// 返回 true；列表为空、在译文页或日期页上、列表不随字形变（见 FanyImeIpc::CandidateListFollowsCharacterSet）、
// 属主已失效时什么都不做，返回 false。
// 只在任务线程上调用。
bool RespellCandidatesForCharacterSetChange();
void HandleImeKey(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);
// DR Dict 查预编辑（Ctrl+Alt+Enter），由键盘钩子经 EnqueueDictionaryPreeditLookup 投递，在工作线程上执行。
void HandleDictionaryPreeditLookupFromHook(uint64_t client_id, uint64_t activation_epoch);
void ClearState();
// count_first_word = false 时这次上屏不进首词命中率（五笔四码唯一自动上屏：用户没有做选择）。
// resolve_live_page: 展开面板点选的候选不在当前页上，MoveToExpandedCandidate 已把工作线程的页
// 和高亮移到它那一项，这里只能按工作线程的列表结算，不能拿屏幕上那一页的页内下标去套。
void ProcessSelectionKey(UINT keycode, uint64_t client_id, uint64_t activation_epoch, int forced_index_in_page = -1,
                         bool count_first_word = true, bool resolve_live_page = false);
void WaitForCandidateRenderSync(UINT keycode);
void ApplyCloudCandidate(const std::string &candidate, const std::string &pinyin, uint64_t generation,
                         const std::optional<metasequoia::OnlineQuery> &query);
void ApplyRescoredOrder();
// 用当前会话状态重查一次候选，保留只活在 series cache 里的云/AI 候选；首屏没变就不请求重画，
// 但内部列表仍会更新（翻页要读到新结果）。调用方负责前置守卫（选词中/造词/子页、owner 有效性）。
// 返回是否请求了新的首屏帧。
bool RequeryCandidatesPreservingOnline(const FanyImeIpc::CandidateUiOwner &owner);
// 组合边界（提交、隐藏、清理）重置重排重查额度；同一串重新输入时不得继承上一段用掉的次数。
void ResetRescoreRequeryBudget();
void ApplyAiCandidate(const std::string &candidate, const std::string &identity, uint64_t generation,
                      const std::optional<metasequoia::OnlineQuery> &query);
void ApplyEnglishCandidates(std::vector<WordItem> candidates, const std::string &input, uint64_t generation);
void ApplyCandidateTranslations(std::vector<EnglishIme::TranslationResult> results, uint64_t generation, bool merge);
// 词库查回来的音标：写进缓存，候选窗开着就重组当前页。
void ApplyCandidatePhonetics(std::vector<EnglishIme::Phonetic> phonetics);
// 英文候选模式下要停靠在候选窗旁的 DR Dict 弹窗显示哪个词：高亮的英文候选（小写）；不该显示时为空。
// 组页时随页面快照发给界面线程，由它连同候选卡片的位置交给 DrDictDock。
std::string DrDictDockWord(const WordItem &highlighted);
void ApplyMixedCandidates(MixedCandidates::Result result, const std::string &input, uint64_t generation);
// permanent：造词模式里亲手造的词，直接正式入库；其余落库（整句、云联想、AI）按临时自动新词处理。
void EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word, bool pinyin_is_canonical = false,
                                bool permanent = false);
bool ResolveCandidateItem(int one_based_index, WordItem &item);
bool SendCurrentDataToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);
} // namespace FanyNamedPipe

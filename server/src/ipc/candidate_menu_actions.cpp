#include "ipc/candidate_menu_actions.h"

#include "engine/core/candidate_traits.h"
#include "engine/local_modes/date_time_query.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "mixed/date_time_candidates.h"

#include <fmt/xchar.h>
#include <utf8.h>

namespace FanyNamedPipe
{
namespace
{
const wchar_t *ActionName(CandidateUiAction action)
{
    switch (action)
    {
    case CandidateUiAction::Pin:
        return L"pin";
    case CandidateUiAction::Delete:
        return L"delete";
    case CandidateUiAction::FixPosition:
        return L"fix-position";
    case CandidateUiAction::ClearPosition:
        return L"clear-position";
    default:
        return L"other";
    }
}

struct FailureLog
{
    CandidateUiAction action;
    const WordItem &item;
    CandidateMenuStore &store;

    void Check(bool written, const wchar_t *write) const
    {
        if (!written)
            store.LogFailure(fmt::format(L"[candidate-menu] write not applied action={} source={} scheme={} write={}",
                                         ActionName(action), static_cast<int>(item.source),
                                         static_cast<int>(item.scheme), write));
    }
};

// 日期时间候选（混进普通候选的、rq / sj 页上的、Shift+K 里的）不在任何词库里，置顶和固定位置记在各组自己的
// 顺序与固定位置上；删除没有意义，不做。
void ApplyToDateTimeFormat(CandidateUiAction action, const WordItem &item, int fixed_position, const FailureLog &log)
{
    const std::string keyword = DateTimeKeywordForFormat(item.pinyin);
    const std::string category = metasequoia::local_modes::date_time_category(keyword);
    if (category.empty())
        return;
    const std::string context_key = user_dictionary::date_time_fixed_position_context(category);
    if (action == CandidateUiAction::Pin)
        log.Check(
            log.store.PinDateTimeFormat(category, metasequoia::local_modes::date_time_format_ids(keyword), item.pinyin),
            L"date-time-order");
    else if (action == CandidateUiAction::FixPosition)
        log.Check(log.store.FixPosition(context_key, item.pinyin, item.pinyin, fixed_position), L"fixed-position");
    else if (action == CandidateUiAction::ClearPosition)
        log.Check(log.store.ClearPosition(context_key, item.pinyin, item.pinyin), L"clear-position");
}

bool Actionable(CandidateUiAction action, const WordItem &item)
{
    if ((is_synthesized_source(item.source) && item.source != CandidateSource::EnglishDictionary &&
         !(item.source == CandidateSource::Generated && item.scheme == SchemeType::JapaneseRomaji)) ||
        item.latin_word)
        return false;
    // 注音候选来自只读的 msime-zhuyin.db（provider 是 kNoMutation），没有可写的用户层：置顶会按注音键写进
    // 拼音主库和日志，删除、固定位置也无处生效。四个操作一律不做。
    if (item.scheme == SchemeType::Zhuyin)
        return false;
    // 长词前缀补全（#1343）的键比首选长：置顶会拿同页别的键的权重当阶梯，固定位置会把它钉在首选的
    // 输入下面，下次首选换了它还占着那一格。删除照常，按它自己的完整读音删。
    return !(item.prefix_completion && (action == CandidateUiAction::Pin || action == CandidateUiAction::FixPosition));
}

void Pin(const WordItem &item, const CandidateMenuContext &context, const std::string &context_key,
         const std::string &entry_key, const FailureLog &log)
{
    if (item.source == CandidateSource::EnglishDictionary)
    {
        log.Check(log.store.PinEnglish(context_key, context.page_items, entry_key, item.word), L"english-ranking");
        // 上面只把它排到英文里的第一；混输里还要把这个输入的英文槽位挪到首位。
        if (context.english_slot_code)
            log.Check(log.store.MoveEnglishSlotToFirst(*context.english_slot_code), L"english-slot");
        return;
    }
    const auto kind = item.scheme == SchemeType::JapaneseRomaji ? user_dictionary::DictionaryKind::Japanese
                      : item.scheme == SchemeType::Wubi         ? context.wubi_kind
                                                                : user_dictionary::DictionaryKind::Pinyin;
    log.Check(
        log.store.PinWord(context_key, FanyImeIpc::FirstVariantsOnly(context.page_items), entry_key, item.word, kind),
        L"word-ranking");
}

// 返回 false 表示这个候选不删，调用方也不必重建列表。
bool Delete(const WordItem &item, const CandidateMenuContext &context, const std::string &entry_key,
            const FailureLog &log)
{
    if (item.source == CandidateSource::EnglishDictionary)
        log.Check(log.store.DeleteEnglish(entry_key, item.word), L"delete-english");
    else if (item.scheme == SchemeType::JapaneseRomaji)
        log.Check(log.store.DeleteJapanese(entry_key, item.word), L"delete-japanese");
    else if (utf8::distance(item.word.begin(), item.word.end()) == 1)
        return false;
    else
    {
        // Pinyin candidates carry both the typed code and, when available, the canonical quanpin database key.
        // Delete with the canonical key so a raw shuangpin sequence is not mistaken for an equally valid quanpin
        // spelling.
        const std::string &pinyin = item.canonical_pinyin.empty() ? item.pinyin : item.canonical_pinyin;
        const bool removed = log.store.DeleteEngineWord(pinyin, item.word, item.scheme);
        log.Check(removed, L"delete-word");
        if (removed)
            log.store.ForgetVariants(context.variant_scope, item);
    }
    return true;
}
} // namespace

CandidateMenuRefresh ApplyCandidateMenuAction(CandidateUiAction action, const WordItem &item, int fixed_position,
                                              const CandidateMenuContext &context, CandidateMenuStore &store)
{
    if (metasequoia::local_modes::is_date_time_menu_item(item))
        return CandidateMenuRefresh::None;
    const FailureLog log{action, item, store};
    if (item.source == CandidateSource::DateTime)
    {
        ApplyToDateTimeFormat(action, item, fixed_position, log);
        return CandidateMenuRefresh::DateTime;
    }
    if (!Actionable(action, item))
        return CandidateMenuRefresh::None;

    const bool english = item.source == CandidateSource::EnglishDictionary;
    const std::string &context_key = english ? context.english_context_key : context.ranking_context_key;
    const std::string &entry_key = english ? item.pinyin : context.ranking_entry_key;
    if (action == CandidateUiAction::Pin)
        Pin(item, context, context_key, entry_key, log);
    else if (action == CandidateUiAction::Delete)
    {
        if (!Delete(item, context, entry_key, log))
            return CandidateMenuRefresh::None;
    }
    else if (action == CandidateUiAction::FixPosition)
        log.Check(store.FixPosition(context_key, entry_key, item.word, fixed_position), L"fixed-position");
    else
        log.Check(store.ClearPosition(context_key, entry_key, item.word), L"clear-position");
    // 置顶、固定作用在整组写法上；用户点的若不是这组排第一的写法，按它改写法记录：点中的是地区默认
    // 第一写法时删掉记录，否则记下它。调用方紧接着重建列表，要读到新记录，所以这里同步写。
    if (action == CandidateUiAction::Pin || action == CandidateUiAction::FixPosition)
        store.RememberVariant(context.variant_scope, item);
    return CandidateMenuRefresh::Candidates;
}
} // namespace FanyNamedPipe

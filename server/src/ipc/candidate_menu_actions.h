#pragma once

#include "engine/core/word_item.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "ipc/event_listener.h"
#include "ipc/traditional_variant_choice_policy.h"

#include <optional>
#include <string>
#include <vector>

namespace FanyNamedPipe
{
enum class CandidateMenuRefresh
{
    None,
    Candidates,
    DateTime,
};

struct CandidateMenuContext
{
    const std::vector<WordItem> &page_items;
    std::string ranking_context_key;
    std::string ranking_entry_key;
    std::string english_context_key;
    // 置顶英文候选后还要挪到首位的英文槽位；不需要挪时为空。
    std::optional<std::string> english_slot_code;
    FanyImeIpc::VariantChoiceScope variant_scope;
    user_dictionary::DictionaryKind wubi_kind = user_dictionary::DictionaryKind::Wubi;
};

class CandidateMenuStore
{
  public:
    virtual ~CandidateMenuStore() = default;
    virtual bool PinEnglish(const std::string &context_key, const std::vector<WordItem> &items,
                            const std::string &entry_key, const std::string &word) = 0;
    virtual bool MoveEnglishSlotToFirst(const std::string &code) = 0;
    virtual bool PinWord(const std::string &context_key, const std::vector<WordItem> &items,
                         const std::string &entry_key, const std::string &word,
                         user_dictionary::DictionaryKind kind) = 0;
    virtual bool DeleteEnglish(const std::string &entry_key, const std::string &word) = 0;
    virtual bool DeleteJapanese(const std::string &entry_key, const std::string &word) = 0;
    virtual bool DeleteEngineWord(const std::string &pinyin, const std::string &word, SchemeType scheme) = 0;
    virtual bool FixPosition(const std::string &context_key, const std::string &entry_key, const std::string &word,
                             int position) = 0;
    virtual bool ClearPosition(const std::string &context_key, const std::string &entry_key,
                               const std::string &word) = 0;
    virtual bool PinDateTimeFormat(const std::string &category, const std::vector<std::string> &default_ids,
                                   const std::string &format_id) = 0;
    virtual void RememberVariant(const FanyImeIpc::VariantChoiceScope &scope, const WordItem &item) = 0;
    virtual void ForgetVariants(const FanyImeIpc::VariantChoiceScope &scope, const WordItem &item) = 0;
    virtual void LogFailure(const std::wstring &line) = 0;
};

// 右键菜单的置顶、删除、固定位置、取消固定：决定哪些候选不处理、写哪个库、用哪个键。返回值说明调用方要怎样重建列表。
CandidateMenuRefresh ApplyCandidateMenuAction(CandidateUiAction action, const WordItem &item, int fixed_position,
                                              const CandidateMenuContext &context, CandidateMenuStore &store);
} // namespace FanyNamedPipe

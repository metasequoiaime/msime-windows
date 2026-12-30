#pragma once

#include "engine/core/word_item.h"
#include "ai/ai_assistant.h"
#include "english/english_ime.h"
#include "ipc/traditional_variant_choice_policy.h"
#include "mixed/mixed_candidates.h"
#include "typing/input_history.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace typing
{
class ReplyOutlet
{
  public:
    virtual ~ReplyOutlet() = default;
    virtual bool ClientNegotiatedCompositionRestore(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseCandidateKeys(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseBracketCandidates(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseUnitEditing(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseKanaLayout(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseScriptKeys(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseScriptComposition(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedJapaneseModeShortcut(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedReverseTemporaryInput(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedCaretStateIndicator(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedLanguageSwitchRequest(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedLanguageSwitchTarget(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedInputStateShortcuts(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedTemporaryJapanese(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedServerCompositionCancel(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedLongCommitText(uint64_t client_id) = 0;
    virtual bool ClientNegotiatedVerbatimCandidate(uint64_t client_id) = 0;
    virtual bool IsPipeActivationCurrent(uint64_t client_id, uint64_t activation_epoch) = 0;
    virtual bool SendToTsfClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                             uint64_t request_id, const std::wstring &pipeData) = 0;
    virtual bool SendLongCommitTextToTsfClient(uint64_t client_id, uint64_t activation_epoch, UINT base_type,
                                               uint64_t request_id, const std::wstring &text) = 0;
    virtual bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, UINT msg_type,
                                                         const std::wstring &pipeData) = 0;
    virtual bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                                         const std::wstring &pipeData) = 0;
    virtual void SendToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData) = 0;
    virtual void BroadcastToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData) = 0;
    virtual void BroadcastConfiguredInputModeState(uint64_t excluded_input_mode_client_id = 0) = 0;
    virtual int WriteDataToSharedMemory(const std::wstring &candidate_string, bool write_flag) = 0;
};

class WindowOutlet
{
  public:
    virtual ~WindowOutlet() = default;
    virtual HWND CandidateWindow() = 0;
    virtual HWND CaretStateWindow() = 0;
    virtual HWND ToolbarWindow() = 0;
    virtual BOOL PostWindowMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam) = 0;
    virtual BOOL IsWindow(HWND window) = 0;
    virtual int GetServerCapsLockState() = 0;
};

class AsyncRequestOutlet
{
  public:
    virtual ~AsyncRequestOutlet() = default;
    virtual void AiInputChanged(AiAssistant::Request request, std::uint64_t generation) = 0;
    virtual void CloudInputChanged(const std::string &input, bool japanese, std::uint64_t generation) = 0;
    virtual bool EnglishIsRunning() = 0;
    virtual void EnglishInputChanged(const std::string &input, bool dedicated_mode, size_t mixed_min_prefix,
                                     std::uint64_t generation) = 0;
    virtual bool EnglishIsCurrent(const std::string &input, uint64_t generation, bool dedicated_mode = false) = 0;
    virtual bool IsTranslationCurrent(uint64_t generation) = 0;
    virtual void RequestTranslations(std::vector<EnglishIme::TranslationQuery> queries,
                                     bool local_english_source = true, bool local_chinese_source = true) = 0;
    virtual void ClearTranslations() = 0;
    virtual void RequestPhonetics(std::vector<std::string> terms) = 0;
    virtual void MixedInputChanged(MixedCandidates::Request request, std::uint64_t generation) = 0;
    virtual bool MixedIsCurrent(const std::string &input, uint64_t generation) = 0;
    virtual void RequestTranslationMisses(std::vector<EnglishIme::TranslationQuery> queries, uint64_t generation) = 0;
    virtual void ClearCloudTranslations() = 0;
    virtual std::string LookupTranslationCache(const std::string &key, EnglishIme::TranslationDirection direction) = 0;
    virtual std::string TranslationProviderScope() = 0;
    virtual void PreloadChineseConverter() = 0;
};

class LearningOutlet
{
  public:
    virtual ~LearningOutlet() = default;
    virtual void EnqueueAdjustCandidateRankingTask(bool english, bool wubi, const std::string &context_key,
                                                   const std::string &entry_key, const std::string &word,
                                                   uint64_t client_id, uint64_t activation_epoch,
                                                   const std::string &canonical_pinyin, bool confirm_temporary_pinyin,
                                                   bool allow_ranking_fallback,
                                                   const std::vector<WordItem> *ranking_candidates = nullptr,
                                                   bool japanese = false) = 0;
    virtual void EnqueueBumpPinyinWeightTask(const std::string &key, const std::string &word, uint64_t client_id,
                                             uint64_t activation_epoch) = 0;
    virtual void EnqueueLearnEnteredEnglishWordTask(const std::string &word) = 0;
    virtual void EnqueueLearnQuickPhraseOrderTask(const std::string &code, const std::string &word, bool first_in_group,
                                                  int ordinary_rank, uint64_t client_id, uint64_t activation_epoch) = 0;
    virtual void EnqueueLearnEnglishSlotTask(const std::string &code, int english_index,
                                             std::optional<int> selected_index, int max_slot, uint64_t client_id,
                                             uint64_t activation_epoch) = 0;
    virtual void EnqueueLearnDateTimeOrderTask(const std::string &format_id, uint64_t client_id,
                                               uint64_t activation_epoch) = 0;
    virtual void EnqueueRememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                                   const WordItem &item) = 0;
    virtual void EnqueueRememberOrForgetComposedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                                   const FanyImeIpc::ComposedWordSegments &segments,
                                                                   const std::string &key, const std::string &word,
                                                                   const std::string &committed_text) = 0;
    virtual void EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word,
                                            bool pinyin_is_canonical = false, bool permanent = false) = 0;
    virtual const FanyImeIpc::RememberedSpellingLookup &RememberedSpellingFromUserJournal() = 0;
    virtual void RecordCandidateSelection(bool is_first, int day_key = 0) = 0;
};

template <class Outlet> class FieldGuarded
{
  public:
    FieldGuarded(Outlet &outlet, const InputHistory &field) : outlet_(outlet), field_(field)
    {
    }
    Outlet *OutsideSensitiveFields() const
    {
        return field_.SensitiveField() ? nullptr : &outlet_;
    }
    Outlet &InEveryField() const
    {
        return outlet_;
    }
    template <class Content> Content Withheld(Content content) const
    {
        if (field_.SensitiveField())
            return {};
        return content;
    }

  private:
    Outlet &outlet_;
    const InputHistory &field_;
};

class AsyncRequestGate final : public AsyncRequestOutlet
{
  public:
    AsyncRequestGate(AsyncRequestOutlet &outlet, const InputHistory &field);
    void AiInputChanged(AiAssistant::Request request, std::uint64_t generation) override;
    void CloudInputChanged(const std::string &input, bool japanese, std::uint64_t generation) override;
    bool EnglishIsRunning() override;
    void EnglishInputChanged(const std::string &input, bool dedicated_mode, size_t mixed_min_prefix,
                             std::uint64_t generation) override;
    bool EnglishIsCurrent(const std::string &input, uint64_t generation, bool dedicated_mode = false) override;
    bool IsTranslationCurrent(uint64_t generation) override;
    void RequestTranslations(std::vector<EnglishIme::TranslationQuery> queries, bool local_english_source = true,
                             bool local_chinese_source = true) override;
    void ClearTranslations() override;
    void RequestPhonetics(std::vector<std::string> terms) override;
    void MixedInputChanged(MixedCandidates::Request request, std::uint64_t generation) override;
    bool MixedIsCurrent(const std::string &input, uint64_t generation) override;
    void RequestTranslationMisses(std::vector<EnglishIme::TranslationQuery> queries, uint64_t generation) override;
    void ClearCloudTranslations() override;
    std::string LookupTranslationCache(const std::string &key, EnglishIme::TranslationDirection direction) override;
    std::string TranslationProviderScope() override;
    void PreloadChineseConverter() override;

  private:
    FieldGuarded<AsyncRequestOutlet> outlet_;
};

class LearningGate final : public LearningOutlet
{
  public:
    LearningGate(LearningOutlet &outlet, const InputHistory &field);
    void EnqueueAdjustCandidateRankingTask(bool english, bool wubi, const std::string &context_key,
                                           const std::string &entry_key, const std::string &word, uint64_t client_id,
                                           uint64_t activation_epoch, const std::string &canonical_pinyin,
                                           bool confirm_temporary_pinyin, bool allow_ranking_fallback,
                                           const std::vector<WordItem> *ranking_candidates = nullptr,
                                           bool japanese = false) override;
    void EnqueueBumpPinyinWeightTask(const std::string &key, const std::string &word, uint64_t client_id,
                                     uint64_t activation_epoch) override;
    void EnqueueLearnEnteredEnglishWordTask(const std::string &word) override;
    void EnqueueLearnQuickPhraseOrderTask(const std::string &code, const std::string &word, bool first_in_group,
                                          int ordinary_rank, uint64_t client_id, uint64_t activation_epoch) override;
    void EnqueueLearnEnglishSlotTask(const std::string &code, int english_index, std::optional<int> selected_index,
                                     int max_slot, uint64_t client_id, uint64_t activation_epoch) override;
    void EnqueueLearnDateTimeOrderTask(const std::string &format_id, uint64_t client_id,
                                       uint64_t activation_epoch) override;
    void EnqueueRememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                           const WordItem &item) override;
    void EnqueueRememberOrForgetComposedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                           const FanyImeIpc::ComposedWordSegments &segments,
                                                           const std::string &key, const std::string &word,
                                                           const std::string &committed_text) override;
    void EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word,
                                    bool pinyin_is_canonical = false, bool permanent = false) override;
    const FanyImeIpc::RememberedSpellingLookup &RememberedSpellingFromUserJournal() override;
    void RecordCandidateSelection(bool is_first, int day_key = 0) override;

  private:
    FieldGuarded<LearningOutlet> outlet_;
};

struct Outlets
{
    Outlets(ReplyOutlet &reply_outlet, WindowOutlet &window_outlet, AsyncRequestOutlet &async_outlet,
            LearningOutlet &learning_outlet, const InputHistory &field)
        : reply(reply_outlet), window(window_outlet), async(async_outlet, field), learning(learning_outlet, field)
    {
    }

    ReplyOutlet &reply;
    WindowOutlet &window;
    AsyncRequestGate async;
    LearningGate learning;
};
} // namespace typing

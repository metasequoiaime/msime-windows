#include "ipc/event_listener_internal.h"

#include "cloud/cloud_ime.h"
#include "cloud/cloud_translation.h"
#include "conversion/chinese_converter.h"
#include "defines/globals.h"
#include "statistics/stats_candidate_capture.h"
#include "typing/typing_session.h"

#include "window/window_hook.h"

namespace FanyNamedPipe
{
namespace
{
class ServerReplyOutlet final : public typing::ReplyOutlet
{
  public:
    bool ClientNegotiatedCompositionRestore(uint64_t client_id) override
    {
        return ::ClientNegotiatedCompositionRestore(client_id);
    }
    bool ClientNegotiatedJapaneseCandidateKeys(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseCandidateKeys(client_id);
    }
    bool ClientNegotiatedJapaneseBracketCandidates(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseBracketCandidates(client_id);
    }
    bool ClientNegotiatedJapaneseUnitEditing(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseUnitEditing(client_id);
    }
    bool ClientNegotiatedJapaneseKanaLayout(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseKanaLayout(client_id);
    }
    bool ClientNegotiatedJapaneseScriptKeys(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseScriptKeys(client_id);
    }
    bool ClientNegotiatedJapaneseScriptComposition(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseScriptComposition(client_id);
    }
    bool ClientNegotiatedJapaneseModeShortcut(uint64_t client_id) override
    {
        return ::ClientNegotiatedJapaneseModeShortcut(client_id);
    }
    bool ClientNegotiatedReverseTemporaryInput(uint64_t client_id) override
    {
        return ::ClientNegotiatedReverseTemporaryInput(client_id);
    }
    bool ClientNegotiatedCaretStateIndicator(uint64_t client_id) override
    {
        return ::ClientNegotiatedCaretStateIndicator(client_id);
    }
    bool ClientNegotiatedLanguageSwitchRequest(uint64_t client_id) override
    {
        return ::ClientNegotiatedLanguageSwitchRequest(client_id);
    }
    bool ClientNegotiatedLanguageSwitchTarget(uint64_t client_id) override
    {
        return ::ClientNegotiatedLanguageSwitchTarget(client_id);
    }
    bool ClientNegotiatedInputStateShortcuts(uint64_t client_id) override
    {
        return ::ClientNegotiatedInputStateShortcuts(client_id);
    }
    bool ClientNegotiatedTemporaryJapanese(uint64_t client_id) override
    {
        return ::ClientNegotiatedTemporaryJapanese(client_id);
    }
    bool ClientNegotiatedServerCompositionCancel(uint64_t client_id) override
    {
        return ::ClientNegotiatedServerCompositionCancel(client_id);
    }
    bool ClientNegotiatedLongCommitText(uint64_t client_id) override
    {
        return ::ClientNegotiatedLongCommitText(client_id);
    }
    bool ClientNegotiatedVerbatimCandidate(uint64_t client_id) override
    {
        return ::ClientNegotiatedVerbatimCandidate(client_id);
    }
    bool IsPipeActivationCurrent(uint64_t client_id, uint64_t activation_epoch) override
    {
        return ::IsPipeActivationCurrent(client_id, activation_epoch);
    }
    bool SendToTsfClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type, uint64_t request_id,
                                     const std::wstring &pipeData) override
    {
        return ::SendToTsfClientViaNamedpipe(client_id, activation_epoch, msg_type, request_id, pipeData);
    }
    bool SendLongCommitTextToTsfClient(uint64_t client_id, uint64_t activation_epoch, UINT base_type,
                                       uint64_t request_id, const std::wstring &text) override
    {
        return ::SendLongCommitTextToTsfClient(client_id, activation_epoch, base_type, request_id, text);
    }
    bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, UINT msg_type,
                                                 const std::wstring &pipeData) override
    {
        return ::SendToTsfWorkerThreadClientViaNamedpipe(client_id, msg_type, pipeData);
    }
    bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                                 const std::wstring &pipeData) override
    {
        return ::SendToTsfWorkerThreadClientViaNamedpipe(client_id, activation_epoch, msg_type, pipeData);
    }
    void SendToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData) override
    {
        ::SendToTsfWorkerThreadViaNamedpipe(msg_type, pipeData);
    }
    void BroadcastToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData) override
    {
        ::BroadcastToTsfWorkerThreadViaNamedpipe(msg_type, pipeData);
    }
    void BroadcastConfiguredInputModeState(uint64_t excluded_input_mode_client_id) override
    {
        ::BroadcastConfiguredInputModeState(excluded_input_mode_client_id);
    }
    int WriteDataToSharedMemory(const std::wstring &candidate_string, bool write_flag) override
    {
        return ::WriteDataToSharedMemory(candidate_string, write_flag);
    }
};

class ServerWindowOutlet final : public typing::WindowOutlet
{
  public:
    HWND CandidateWindow() override
    {
        return ::host_windows.candidate;
    }
    HWND CaretStateWindow() override
    {
        return ::host_windows.caret_state;
    }
    HWND ToolbarWindow() override
    {
        return ::host_windows.toolbar;
    }
    BOOL PostWindowMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam) override
    {
        return ::PostMessageW(window, message, wparam, lparam);
    }
    BOOL IsWindow(HWND window) override
    {
        return ::IsWindow(window);
    }
    int GetServerCapsLockState() override
    {
        return ::GetServerCapsLockState();
    }
};

class ServerAsyncRequestOutlet final : public typing::AsyncRequestOutlet
{
  public:
    void AiInputChanged(AiAssistant::Request request, std::uint64_t generation) override
    {
        AiAssistant::OnInputChanged(std::move(request), generation);
    }
    void CloudInputChanged(const std::string &input, bool japanese, std::uint64_t generation) override
    {
        CloudIme::OnInputChanged(input, japanese, generation);
    }
    bool EnglishIsRunning() override
    {
        return EnglishIme::IsRunning();
    }
    void EnglishInputChanged(const std::string &input, bool dedicated_mode, size_t mixed_min_prefix,
                             std::uint64_t generation) override
    {
        EnglishIme::OnInputChanged(input, dedicated_mode, mixed_min_prefix, generation);
    }
    bool EnglishIsCurrent(const std::string &input, uint64_t generation, bool dedicated_mode) override
    {
        return EnglishIme::IsCurrent(input, generation, dedicated_mode);
    }
    bool IsTranslationCurrent(uint64_t generation) override
    {
        return EnglishIme::IsTranslationCurrent(generation);
    }
    void RequestTranslations(std::vector<EnglishIme::TranslationQuery> queries, bool local_english_source,
                             bool local_chinese_source) override
    {
        EnglishIme::RequestTranslations(std::move(queries), local_english_source, local_chinese_source);
    }
    void ClearTranslations() override
    {
        EnglishIme::ClearTranslations();
    }
    void RequestPhonetics(std::vector<std::string> terms) override
    {
        EnglishIme::RequestPhonetics(std::move(terms));
    }
    void MixedInputChanged(MixedCandidates::Request request, std::uint64_t generation) override
    {
        MixedCandidates::OnInputChanged(std::move(request), generation);
    }
    bool MixedIsCurrent(const std::string &input, uint64_t generation) override
    {
        return MixedCandidates::IsCurrent(input, generation);
    }
    void RequestTranslationMisses(std::vector<EnglishIme::TranslationQuery> queries, uint64_t generation) override
    {
        CloudTranslation::RequestMisses(std::move(queries), generation);
    }
    void ClearCloudTranslations() override
    {
        CloudTranslation::Clear();
    }
    std::string LookupTranslationCache(const std::string &key, EnglishIme::TranslationDirection direction) override
    {
        return CloudTranslation::LookupCache(key, direction);
    }
    std::string TranslationProviderScope() override
    {
        return CloudTranslation::ActiveProviderScope();
    }
    void PreloadChineseConverter() override
    {
        ChineseConverter::PreloadInBackground();
    }
};

class ServerLearningOutlet final : public typing::LearningOutlet
{
  public:
    void EnqueueAdjustCandidateRankingTask(bool english, bool wubi, const std::string &context_key,
                                           const std::string &entry_key, const std::string &word, uint64_t client_id,
                                           uint64_t activation_epoch, const std::string &canonical_pinyin,
                                           bool confirm_temporary_pinyin, bool allow_ranking_fallback,
                                           const std::vector<WordItem> *ranking_candidates, bool japanese) override
    {
        FanyNamedPipe::EnqueueAdjustCandidateRankingTask(english, wubi, context_key, entry_key, word, client_id,
                                                         activation_epoch, canonical_pinyin, confirm_temporary_pinyin,
                                                         allow_ranking_fallback, ranking_candidates, japanese);
    }
    void EnqueueBumpPinyinWeightTask(const std::string &key, const std::string &word, uint64_t client_id,
                                     uint64_t activation_epoch) override
    {
        FanyNamedPipe::EnqueueBumpPinyinWeightTask(key, word, client_id, activation_epoch);
    }
    void EnqueueLearnEnteredEnglishWordTask(const std::string &word) override
    {
        FanyNamedPipe::EnqueueLearnEnteredEnglishWordTask(word);
    }
    void EnqueueLearnQuickPhraseOrderTask(const std::string &code, const std::string &word, bool first_in_group,
                                          int ordinary_rank, uint64_t client_id, uint64_t activation_epoch) override
    {
        FanyNamedPipe::EnqueueLearnQuickPhraseOrderTask(code, word, first_in_group, ordinary_rank, client_id,
                                                        activation_epoch);
    }
    void EnqueueLearnEnglishSlotTask(const std::string &code, int english_index, std::optional<int> selected_index,
                                     int max_slot, uint64_t client_id, uint64_t activation_epoch) override
    {
        FanyNamedPipe::EnqueueLearnEnglishSlotTask(code, english_index, selected_index, max_slot, client_id,
                                                   activation_epoch);
    }
    void EnqueueLearnDateTimeOrderTask(const std::string &format_id, uint64_t client_id,
                                       uint64_t activation_epoch) override
    {
        FanyNamedPipe::EnqueueLearnDateTimeOrderTask(format_id, client_id, activation_epoch);
    }
    void EnqueueRememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                           const WordItem &item) override
    {
        FanyNamedPipe::EnqueueRememberOrForgetSelectedTraditionalVariant(scope, item);
    }
    void EnqueueRememberOrForgetComposedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                           const FanyImeIpc::ComposedWordSegments &segments,
                                                           const std::string &key, const std::string &word,
                                                           const std::string &committed_text) override
    {
        FanyNamedPipe::EnqueueRememberOrForgetComposedTraditionalVariant(scope, segments, key, word, committed_text);
    }
    void EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word, bool pinyin_is_canonical,
                                    bool permanent) override
    {
        FanyNamedPipe::EnqueueStoreUserPhraseTask(pinyin, word, pinyin_is_canonical, permanent);
    }
    const FanyImeIpc::RememberedSpellingLookup &RememberedSpellingFromUserJournal() override
    {
        return FanyNamedPipe::RememberedSpellingFromUserJournal();
    }
    void RecordCandidateSelection(bool is_first, int day_key) override
    {
        MsimeStats::RecordCandidateSelection(is_first, day_key);
    }
};

} // namespace
} // namespace FanyNamedPipe

typing::Outlets &SessionOutlets()
{
    using namespace FanyNamedPipe;
    static ServerReplyOutlet reply;
    static ServerWindowOutlet window;
    static ServerAsyncRequestOutlet async;
    static ServerLearningOutlet learning;
    static typing::Outlets outlets{reply, window, async, learning, typing::Session().input_history()};
    return outlets;
}

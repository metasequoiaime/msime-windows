#include "typing/outlets.h"

namespace typing
{
AsyncRequestGate::AsyncRequestGate(AsyncRequestOutlet &outlet, const InputHistory &field) : outlet_(outlet, field)
{
}

void AsyncRequestGate::AiInputChanged(AiAssistant::Request request, std::uint64_t generation)
{
    outlet_.InEveryField().AiInputChanged(outlet_.Withheld(std::move(request)), generation);
}

void AsyncRequestGate::CloudInputChanged(const std::string &input, bool japanese, std::uint64_t generation)
{
    outlet_.InEveryField().CloudInputChanged(outlet_.Withheld(input), japanese, generation);
}

bool AsyncRequestGate::EnglishIsRunning()
{
    return outlet_.InEveryField().EnglishIsRunning();
}

void AsyncRequestGate::EnglishInputChanged(const std::string &input, bool dedicated_mode, size_t mixed_min_prefix,
                                           std::uint64_t generation)
{
    outlet_.InEveryField().EnglishInputChanged(input, dedicated_mode, mixed_min_prefix, generation);
}

bool AsyncRequestGate::EnglishIsCurrent(const std::string &input, uint64_t generation, bool dedicated_mode)
{
    return outlet_.InEveryField().EnglishIsCurrent(input, generation, dedicated_mode);
}

bool AsyncRequestGate::IsTranslationCurrent(uint64_t generation)
{
    return outlet_.InEveryField().IsTranslationCurrent(generation);
}

void AsyncRequestGate::RequestTranslations(std::vector<EnglishIme::TranslationQuery> queries, bool local_english_source,
                                           bool local_chinese_source)
{
    outlet_.InEveryField().RequestTranslations(std::move(queries), local_english_source, local_chinese_source);
}

void AsyncRequestGate::ClearTranslations()
{
    outlet_.InEveryField().ClearTranslations();
}

void AsyncRequestGate::RequestPhonetics(std::vector<std::string> terms)
{
    outlet_.InEveryField().RequestPhonetics(std::move(terms));
}

void AsyncRequestGate::MixedInputChanged(MixedCandidates::Request request, std::uint64_t generation)
{
    outlet_.InEveryField().MixedInputChanged(std::move(request), generation);
}

bool AsyncRequestGate::MixedIsCurrent(const std::string &input, uint64_t generation)
{
    return outlet_.InEveryField().MixedIsCurrent(input, generation);
}

void AsyncRequestGate::RequestTranslationMisses(std::vector<EnglishIme::TranslationQuery> queries, uint64_t generation)
{
    outlet_.InEveryField().RequestTranslationMisses(outlet_.Withheld(std::move(queries)), generation);
}

void AsyncRequestGate::ClearCloudTranslations()
{
    outlet_.InEveryField().ClearCloudTranslations();
}

std::string AsyncRequestGate::LookupTranslationCache(const std::string &key, EnglishIme::TranslationDirection direction)
{
    return outlet_.InEveryField().LookupTranslationCache(key, direction);
}

std::string AsyncRequestGate::TranslationProviderScope()
{
    return outlet_.InEveryField().TranslationProviderScope();
}

void AsyncRequestGate::PreloadChineseConverter()
{
    outlet_.InEveryField().PreloadChineseConverter();
}

LearningGate::LearningGate(LearningOutlet &outlet, const InputHistory &field) : outlet_(outlet, field)
{
}

void LearningGate::EnqueueAdjustCandidateRankingTask(bool english, bool wubi, const std::string &context_key,
                                                     const std::string &entry_key, const std::string &word,
                                                     uint64_t client_id, uint64_t activation_epoch,
                                                     const std::string &canonical_pinyin, bool confirm_temporary_pinyin,
                                                     bool allow_ranking_fallback,
                                                     const std::vector<WordItem> *ranking_candidates, bool japanese)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueAdjustCandidateRankingTask(english, wubi, context_key, entry_key, word, client_id,
                                                  activation_epoch, canonical_pinyin, confirm_temporary_pinyin,
                                                  allow_ranking_fallback, ranking_candidates, japanese);
}

void LearningGate::EnqueueBumpPinyinWeightTask(const std::string &key, const std::string &word, uint64_t client_id,
                                               uint64_t activation_epoch)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueBumpPinyinWeightTask(key, word, client_id, activation_epoch);
}

void LearningGate::EnqueueLearnEnteredEnglishWordTask(const std::string &word)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueLearnEnteredEnglishWordTask(word);
}

void LearningGate::EnqueueLearnQuickPhraseOrderTask(const std::string &code, const std::string &word,
                                                    bool first_in_group, int ordinary_rank, uint64_t client_id,
                                                    uint64_t activation_epoch)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueLearnQuickPhraseOrderTask(code, word, first_in_group, ordinary_rank, client_id,
                                                 activation_epoch);
}

void LearningGate::EnqueueLearnEnglishSlotTask(const std::string &code, int english_index,
                                               std::optional<int> selected_index, int max_slot, uint64_t client_id,
                                               uint64_t activation_epoch)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueLearnEnglishSlotTask(code, english_index, selected_index, max_slot, client_id, activation_epoch);
}

void LearningGate::EnqueueLearnDateTimeOrderTask(const std::string &format_id, uint64_t client_id,
                                                 uint64_t activation_epoch)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueLearnDateTimeOrderTask(format_id, client_id, activation_epoch);
}

void LearningGate::EnqueueRememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                                     const WordItem &item)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueRememberOrForgetSelectedTraditionalVariant(scope, item);
}

void LearningGate::EnqueueRememberOrForgetComposedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &scope,
                                                                     const FanyImeIpc::ComposedWordSegments &segments,
                                                                     const std::string &key, const std::string &word,
                                                                     const std::string &committed_text)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueRememberOrForgetComposedTraditionalVariant(scope, segments, key, word, committed_text);
}

void LearningGate::EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word,
                                              bool pinyin_is_canonical, bool permanent)
{
    if (auto *outlet = outlet_.OutsideSensitiveFields())
        outlet->EnqueueStoreUserPhraseTask(pinyin, word, pinyin_is_canonical, permanent);
}

const FanyImeIpc::RememberedSpellingLookup &LearningGate::RememberedSpellingFromUserJournal()
{
    return outlet_.InEveryField().RememberedSpellingFromUserJournal();
}

void LearningGate::RecordCandidateSelection(bool is_first, int day_key)
{
    outlet_.InEveryField().RecordCandidateSelection(is_first, day_key);
}
} // namespace typing

#pragma once

#include "english/english_ime.h"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace typing
{
struct Gloss
{
    std::string text;
    // english.db glosses use ", " between synonyms of one sense; a cloud gloss is
    // a sentence whose commas are punctuation, so only dictionary glosses may be
    // trimmed at them.
    bool from_dictionary = false;
};

std::string TranslationIdentity(const EnglishIme::TranslationQuery &query, const std::string &target_language);

class Annotations
{
  public:
    static constexpr std::size_t kMaxGlosses = 2048;
    static constexpr std::size_t kMaxPhonetics = 2048;

    // Glosses are a cache keyed by TranslationIdentity, not the current page's
    // results: the next keystroke's page mostly repeats the same words, and
    // rebuilding it without their glosses first shrank every row, then grew it back
    // once the lookup answered. Bounded like the cloud cache, and dropped whenever
    // the provider set changes (the target language is already in the identity).
    const Gloss *FindGloss(const std::string &identity) const;
    bool StoreGloss(const std::string &identity, Gloss gloss);
    bool DropGloss(const std::string &identity);
    void ClearGlosses();
    void UseProviderScope(const std::string &scope);

    bool BeginTranslationRequest(std::string signature);
    bool CancelTranslationRequest();
    bool HasTranslationSignature() const;

    // 候选旁的音标（english.db 的 en_ipa），按小写词或短语缓存；查过但没有的存空串，不再请求。
    const std::string *FindPhonetic(const std::string &term) const;
    std::vector<std::string> RequestPhonetics(const std::vector<std::string> &page_terms);
    bool StorePhonetics(std::vector<EnglishIme::Phonetic> phonetics);

  private:
    std::unordered_map<std::string, Gloss> glosses_;
    std::string provider_scope_;
    std::string translation_signature_;
    std::unordered_map<std::string, std::string> phonetics_;
    std::string phonetics_in_flight_;
};
} // namespace typing

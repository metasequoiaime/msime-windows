#include "typing/annotations.h"

#include <algorithm>
#include <utility>

namespace typing
{
std::string TranslationIdentity(const EnglishIme::TranslationQuery &query, const std::string &target_language)
{
    return target_language + ":" +
           (query.direction == EnglishIme::TranslationDirection::EnglishToChinese ? "e:" : "z:") + query.key;
}

const Gloss *Annotations::FindGloss(const std::string &identity) const
{
    const auto found = glosses_.find(identity);
    return found == glosses_.end() ? nullptr : &found->second;
}

bool Annotations::StoreGloss(const std::string &identity, Gloss gloss)
{
    const auto existing = glosses_.find(identity);
    if (existing != glosses_.end() && existing->second.text == gloss.text &&
        existing->second.from_dictionary == gloss.from_dictionary)
        return false;
    if (glosses_.size() >= kMaxGlosses && existing == glosses_.end())
        glosses_.clear();
    glosses_[identity] = std::move(gloss);
    return true;
}

bool Annotations::DropGloss(const std::string &identity)
{
    return glosses_.erase(identity) > 0;
}

void Annotations::ClearGlosses()
{
    glosses_.clear();
}

void Annotations::UseProviderScope(const std::string &scope)
{
    if (scope == provider_scope_)
        return;
    provider_scope_ = scope;
    glosses_.clear();
}

bool Annotations::BeginTranslationRequest(std::string signature)
{
    if (signature == translation_signature_)
        return false;
    translation_signature_ = std::move(signature);
    return true;
}

bool Annotations::CancelTranslationRequest()
{
    const bool requested = HasTranslationSignature();
    translation_signature_.clear();
    return requested;
}

bool Annotations::HasTranslationSignature() const
{
    return !translation_signature_.empty();
}

const std::string *Annotations::FindPhonetic(const std::string &term) const
{
    const auto found = phonetics_.find(term);
    return found == phonetics_.end() ? nullptr : &found->second;
}

std::vector<std::string> Annotations::RequestPhonetics(const std::vector<std::string> &page_terms)
{
    std::vector<std::string> missing;
    std::string request;
    for (const auto &term : page_terms)
    {
        if (FindPhonetic(term) || std::find(missing.begin(), missing.end(), term) != missing.end())
            continue;
        missing.push_back(term);
        request += term + '\n';
    }
    if (missing.empty() || request == phonetics_in_flight_)
        return {};
    phonetics_in_flight_ = std::move(request);
    return missing;
}

bool Annotations::StorePhonetics(std::vector<EnglishIme::Phonetic> phonetics)
{
    // 这一批答复回来了，之后组页时还缺的（翻页、换词）可以再请求。
    phonetics_in_flight_.clear();
    bool found_any = false;
    for (auto &phonetic : phonetics)
    {
        if (phonetics_.size() >= kMaxPhonetics && phonetics_.find(phonetic.term) == phonetics_.end())
            phonetics_.clear();
        found_any = found_any || !phonetic.ipa.empty();
        phonetics_[std::move(phonetic.term)] = std::move(phonetic.ipa);
    }
    return found_any;
}
} // namespace typing

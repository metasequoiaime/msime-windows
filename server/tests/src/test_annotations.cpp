#include "typing/annotations.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <vector>

namespace
{
using Terms = std::vector<std::string>;
}

TEST_CASE(annotations_do_not_request_the_same_page_of_phonetics_twice)
{
    typing::Annotations annotations;
    REQUIRE(annotations.RequestPhonetics({"cat", "dog", "cat"}) == (Terms{"cat", "dog"}));
    REQUIRE(annotations.RequestPhonetics({"cat", "dog"}).empty());
    REQUIRE(annotations.RequestPhonetics({"owl"}) == Terms{"owl"});

    REQUIRE(annotations.StorePhonetics({{"cat", "kat"}, {"dog", ""}}));
    REQUIRE_EQ(*annotations.FindPhonetic("cat"), std::string("kat"));
    REQUIRE(annotations.RequestPhonetics({"cat", "dog"}).empty());
    REQUIRE(annotations.RequestPhonetics({"cat", "owl"}) == Terms{"owl"});
    REQUIRE(!annotations.StorePhonetics({{"owl", ""}}));
}

TEST_CASE(annotations_keep_glosses_until_the_provider_set_changes_or_the_cache_is_full)
{
    typing::Annotations annotations;
    annotations.UseProviderScope("a");
    REQUIRE(annotations.StoreGloss("cat", {"mao", true}));
    REQUIRE(!annotations.StoreGloss("cat", {"mao", true}));
    REQUIRE(annotations.StoreGloss("cat", {"mao", false}));
    annotations.UseProviderScope("a");
    REQUIRE(annotations.FindGloss("cat") != nullptr);
    annotations.UseProviderScope("b");
    REQUIRE(annotations.FindGloss("cat") == nullptr);
    REQUIRE(!annotations.DropGloss("cat"));

    for (std::size_t i = 0; i < typing::Annotations::kMaxGlosses; ++i)
        annotations.StoreGloss(std::to_string(i), {"x", true});
    annotations.StoreGloss("0", {"y", true});
    REQUIRE(annotations.FindGloss("1") != nullptr);
    annotations.StoreGloss("one more", {"x", true});
    REQUIRE(annotations.FindGloss("1") == nullptr);
    REQUIRE(annotations.FindGloss("one more") != nullptr);
}

TEST_CASE(annotations_ask_for_translations_only_when_the_page_changes)
{
    typing::Annotations annotations;
    REQUIRE(!annotations.BeginTranslationRequest(""));
    REQUIRE(!annotations.CancelTranslationRequest());
    REQUIRE(annotations.BeginTranslationRequest("3:cat"));
    REQUIRE(!annotations.BeginTranslationRequest("3:cat"));
    REQUIRE(annotations.HasTranslationSignature());
    REQUIRE(annotations.CancelTranslationRequest());
    REQUIRE(annotations.BeginTranslationRequest("3:cat"));
}

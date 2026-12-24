#include "cloud/cloud_translation.h"
#include "ipc/candidate_translation_query.h"
#include "ipc/translation_page_visibility.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <vector>

namespace
{
std::string CanonicalKey(const WordItem &item)
{
    EnglishIme::TranslationQuery query;
    return FanyImeIpc::CandidateTranslationQuery(item, query) ? query.key : std::string{};
}

WordItem TraditionalRow(const std::string &simplified, const std::string &traditional)
{
    WordItem item("", simplified, 0);
    item.output_text = traditional;
    return item;
}
} // namespace

TEST_CASE(candidate_translation_query_uses_canonical_keys)
{
    EnglishIme::TranslationQuery query;

    // Traditional display: the key is the simplified base word, never output_text.
    REQUIRE(FanyImeIpc::CandidateTranslationQuery(TraditionalRow("马上", "馬上"), query));
    REQUIRE_EQ(query.key, std::string("马上"));
    REQUIRE(query.direction == EnglishIme::TranslationDirection::ChineseToEnglish);
    REQUIRE(query.online_allowed);

    // english.db rows key on the dictionary's own key in item.pinyin, not the displayed spelling.
    REQUIRE(FanyImeIpc::CandidateTranslationQuery(
        WordItem("according to", "According To", 0, CandidateSource::EnglishDictionary), query));
    REQUIRE_EQ(query.key, std::string("according to"));
    REQUIRE(query.direction == EnglishIme::TranslationDirection::EnglishToChinese);
    REQUIRE(query.online_allowed);

    // English mixed into Chinese input keys on its lowercased text.
    REQUIRE(FanyImeIpc::CandidateTranslationQuery(WordItem("", "iPhone", 0, CandidateSource::Generated), query));
    REQUIRE_EQ(query.key, std::string("iphone"));
    REQUIRE(query.direction == EnglishIme::TranslationDirection::EnglishToChinese);
    REQUIRE(query.online_allowed);

    // Rows that never carry a gloss.
    REQUIRE(!FanyImeIpc::CandidateTranslationQuery(WordItem("", "😀", 0, CandidateSource::Emoji), query));
    REQUIRE(!FanyImeIpc::CandidateTranslationQuery(WordItem("", "马上", 0, CandidateSource::DateTime), query));
    REQUIRE(!FanyImeIpc::CandidateTranslationQuery(WordItem("", "", 0), query));
}

TEST_CASE(quick_phrase_text_is_never_sent_to_an_online_translator)
{
    for (const std::string text : {"张三的家庭住址", "my home address"})
    {
        const WordItem phrase("", text, 0, CandidateSource::QuickPhrase);
        EnglishIme::TranslationQuery query;
        REQUIRE(FanyImeIpc::CandidateTranslationQuery(phrase, query));

        std::vector<EnglishIme::TranslationQuery> alone;
        FanyImeIpc::AddPageTranslationQuery(alone, query);
        std::vector<EnglishIme::TranslationQuery> misses;
        FanyImeIpc::AddOnlineMiss(misses, EnglishIme::LocalTranslationResult(alone.front(), ""));
        REQUIRE(misses.empty());
        REQUIRE(FanyImeIpc::MayShowGloss(query, true));
        REQUIRE(!FanyImeIpc::MayShowGloss(query, false));

        EnglishIme::TranslationQuery ordinary_query;
        REQUIRE(FanyImeIpc::CandidateTranslationQuery(WordItem("", text, 0), ordinary_query));
        REQUIRE(FanyImeIpc::MayShowGloss(ordinary_query, false));
        for (const bool phrase_first : {true, false})
        {
            std::vector<EnglishIme::TranslationQuery> both;
            FanyImeIpc::AddPageTranslationQuery(both, phrase_first ? query : ordinary_query);
            FanyImeIpc::AddPageTranslationQuery(both, phrase_first ? ordinary_query : query);
            REQUIRE_EQ(both.size(), size_t{1});
            std::vector<EnglishIme::TranslationQuery> sent;
            FanyImeIpc::AddOnlineMiss(sent, EnglishIme::LocalTranslationResult(both.front(), ""));
            REQUIRE_EQ(sent.size(), size_t{1});
        }
    }
}

TEST_CASE(online_translation_requests_drop_queries_that_must_stay_local)
{
    using Direction = EnglishIme::TranslationDirection;
    std::vector<EnglishIme::TranslationQuery> queries{{"张三的家庭住址", Direction::ChineseToEnglish, false},
                                                      {"马上", Direction::ChineseToEnglish, true},
                                                      {"my home address", Direction::EnglishToChinese}};
    CloudTranslation::DropOfflineQueries(queries);
    REQUIRE_EQ(queries.size(), size_t{1});
    REQUIRE_EQ(queries.front().key, std::string("马上"));
}

// Zhuyin rows come from the native Traditional dictionary: item.word is already Traditional, so the key is whatever
// the caller's converter makes of it. Other schemes never go through the converter.
TEST_CASE(candidate_translation_query_converts_zhuyin_rows_only)
{
    const auto fake_to_simplified = [](const std::string &text) {
        return text == "臺灣" ? std::string("台湾") : std::string("unexpected:") + text;
    };
    EnglishIme::TranslationQuery query;

    WordItem zhuyin("ㄊㄞˊ ㄨㄢ", "臺灣", 0);
    zhuyin.scheme = SchemeType::Zhuyin;
    REQUIRE(FanyImeIpc::CandidateTranslationQuery(zhuyin, query, fake_to_simplified));
    REQUIRE_EQ(query.key, std::string("台湾"));
    REQUIRE(query.direction == EnglishIme::TranslationDirection::ChineseToEnglish);

    REQUIRE(FanyImeIpc::CandidateTranslationQuery(TraditionalRow("马上", "馬上"), query, fake_to_simplified));
    REQUIRE_EQ(query.key, std::string("马上"));

    WordItem zhuyin_english("", "iPhone", 0, CandidateSource::Generated);
    zhuyin_english.scheme = SchemeType::Zhuyin;
    REQUIRE(FanyImeIpc::CandidateTranslationQuery(zhuyin_english, query, fake_to_simplified));
    REQUIRE_EQ(query.key, std::string("iphone"));
}

// The repaint check must see the same keys the translation request was sent with. Comparing against displayed text
// (page_words) missed every Traditional row and every typed-case English word.
TEST_CASE(translation_page_visibility_matches_request_keys_for_real_rows)
{
    const std::vector<WordItem> items{
        TraditionalRow("马上", "馬上"),
        WordItem("hello", "Hello", 0, CandidateSource::EnglishDictionary),
        WordItem("", "iPhone", 0, CandidateSource::Generated),
        TraditionalRow("繁体", "繁體"),
    };
    const std::vector<std::string> page1 = FanyImeIpc::VisiblePageTranslationKeys(items, 0, 3, CanonicalKey);
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page1, {"马上"}));
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page1, {"hello"}));
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page1, {"iphone"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page1, {"馬上", "Hello", "iPhone"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page1, {"繁体"}));

    const std::vector<std::string> page2 = FanyImeIpc::VisiblePageTranslationKeys(items, 3, 3, CanonicalKey);
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page2, {"繁体"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page2, {"马上"}));
}

TEST_CASE(translation_page_visibility_only_sees_current_page_keys)
{
    const std::vector<std::string> page{"跑通", "炮筒"};
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page, {"跑通"}));
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page, {"炮筒", "跑通"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page, {"泡桐"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page, {}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage({}, {"跑通"}));
}

TEST_CASE(translation_page_visibility_matches_simplified_key_under_traditional_display)
{
    struct CandidateRow
    {
        std::string simplified_word;
        std::string displayed_text;
    };
    const std::vector<CandidateRow> items{
        {"等我一下马上好", "等我一下馬上好"},
        {"等我一下", "等我一下"},
        {"繁体候选译文", "繁體候選譯文"},
    };
    const std::vector<std::string> page1_keys = FanyImeIpc::VisiblePageTranslationKeys(
        items, 0, 2, [](const CandidateRow &row) { return row.simplified_word; });
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page1_keys, {"等我一下马上好"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page1_keys, {"繁体候选译文"}));

    const std::vector<std::string> page2_keys = FanyImeIpc::VisiblePageTranslationKeys(
        items, 2, 2, [](const CandidateRow &row) { return row.simplified_word; });
    REQUIRE(FanyImeIpc::AnyTranslatedKeyOnPage(page2_keys, {"繁体候选译文"}));
    REQUIRE(!FanyImeIpc::AnyTranslatedKeyOnPage(page2_keys, {"等我一下马上好"}));

    REQUIRE(FanyImeIpc::VisiblePageTranslationKeys(items, -1, 2, [](const CandidateRow &row) {
                return row.simplified_word;
            }).empty());
    REQUIRE(FanyImeIpc::VisiblePageTranslationKeys(items, 10, 2, [](const CandidateRow &row) {
                return row.simplified_word;
            }).empty());
}

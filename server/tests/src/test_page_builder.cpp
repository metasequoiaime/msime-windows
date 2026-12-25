#include "typing/page_builder.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <utility>
#include <vector>

namespace
{
typing::CandidateList List(std::vector<WordItem> items, int page_size)
{
    typing::CandidateList list;
    list.ui.page_size = page_size;
    list.Replace(std::move(items), "simplified", false);
    return list;
}

WordItem Word(const std::string &word, CandidateSource source = CandidateSource::Database)
{
    WordItem item;
    item.word = word;
    item.source = source;
    return item;
}

typing::PageSettings Settings()
{
    typing::PageSettings settings;
    settings.to_traditional = [](const std::string &text) { return "T" + text; };
    settings.to_simplified = [](const std::string &text) { return text; };
    settings.helpcode_annotation = [](const std::string &, bool) { return std::string(); };
    settings.wubi_annotation = [](const std::string &) { return std::string(); };
    settings.can_expand_candidates = [] { return false; };
    settings.dock_word = [](const WordItem &) { return std::string(); };
    return settings;
}
} // namespace

TEST_CASE(page_builder_second_page_has_its_own_words_and_both_arrows)
{
    auto list = List({Word("a"), Word("b"), Word("c"), Word("d"), Word("e")}, 2);
    list.ui.page_index = 1;
    list.ui.selected_index_in_page = 7;
    const auto build = typing::BuildPage(list, typing::Annotations{}, Settings());
    const auto &page = *build.snapshot;
    REQUIRE(page.page_words == (std::vector<std::wstring>{L"c", L"d"}));
    REQUIRE_EQ(page.page_start, 2);
    REQUIRE_EQ(page.selected_index_in_page, 1);
    REQUIRE(page.has_previous_page);
    REQUIRE(page.has_next_page);
    REQUIRE(!page.letter_labels);
    REQUIRE(list.ui.page_words == page.page_words);
    REQUIRE_EQ(list.ui.selected_index_in_page, 1);
    REQUIRE(list.ui.selected_text == L"d");
}

TEST_CASE(page_builder_keeps_the_next_arrow_on_a_full_last_page_that_can_still_expand)
{
    auto list = List({Word("a"), Word("b")}, 2);
    typing::PageSettings settings = Settings();
    REQUIRE(!typing::BuildPage(list, typing::Annotations{}, settings).snapshot->has_next_page);
    settings.can_expand_candidates = [] { return true; };
    REQUIRE(typing::BuildPage(list, typing::Annotations{}, settings).snapshot->has_next_page);
}

TEST_CASE(page_builder_labels_by_letter_only_for_v_mode_candidates)
{
    typing::PageSettings settings = Settings();
    settings.v_mode_composition = true;
    auto generated = List({Word("x", CandidateSource::Generated)}, 2);
    REQUIRE(typing::BuildPage(generated, typing::Annotations{}, settings).snapshot->letter_labels);
    auto listed = List({Word("x")}, 2);
    REQUIRE(!typing::BuildPage(listed, typing::Annotations{}, settings).snapshot->letter_labels);
}

TEST_CASE(page_builder_shows_cached_glosses_and_hands_out_the_words_that_need_phonetics)
{
    auto list = List({Word("apple", CandidateSource::EnglishDictionary)}, 2);
    list.ui.items[0].pinyin = "apple";
    typing::Annotations annotations;
    annotations.StoreGloss(
        typing::TranslationIdentity({"apple", EnglishIme::TranslationDirection::EnglishToChinese}, "zh"),
        {"n. ping", true});
    typing::PageSettings settings = Settings();
    settings.english_gloss = {true, false, false, "zh"};
    settings.english_phonetics = true;
    auto build = typing::BuildPage(list, annotations, settings);
    REQUIRE_EQ(build.snapshot->page_views[0].translation, std::string("ping"));
    REQUIRE(build.snapshot->page_glosses == std::vector<std::wstring>{L"n. ping"});
    REQUIRE(build.phonetic_terms == std::vector<std::string>{"apple"});
    REQUIRE(build.snapshot->page_views[0].phonetic.empty());

    annotations.StorePhonetics({{"apple", "ap"}});
    build = typing::BuildPage(list, annotations, settings);
    REQUIRE_EQ(build.snapshot->page_views[0].phonetic, std::string("ap"));
    REQUIRE(build.phonetic_terms == std::vector<std::string>{"apple"});

    settings.ui_less = true;
    REQUIRE(typing::BuildPage(list, annotations, settings).phonetic_terms.empty());
}

TEST_CASE(page_builder_shows_a_quick_phrase_only_the_dictionary_gloss)
{
    const std::string identity =
        typing::TranslationIdentity({"apple", EnglishIme::TranslationDirection::EnglishToChinese}, "zh");
    typing::PageSettings settings = Settings();
    settings.english_gloss = {true, false, false, "zh"};
    const auto glosses = [&](CandidateSource source, bool from_dictionary) {
        typing::Annotations annotations;
        annotations.StoreGloss(identity, {"ping", from_dictionary});
        auto list = List({Word("apple", source)}, 2);
        list.ui.items[0].pinyin = "apple";
        return typing::BuildPage(list, annotations, settings).snapshot->page_glosses;
    };
    REQUIRE(glosses(CandidateSource::QuickPhrase, false) == std::vector<std::wstring>{L""});
    REQUIRE(glosses(CandidateSource::QuickPhrase, true) == std::vector<std::wstring>{L"ping"});
    REQUIRE(glosses(CandidateSource::EnglishDictionary, false) == std::vector<std::wstring>{L"ping"});
}

TEST_CASE(page_builder_an_empty_page_keeps_the_highlight_in_range)
{
    auto list = List({}, 2);
    const auto build = typing::BuildPage(list, typing::Annotations{}, Settings());
    REQUIRE_EQ(build.snapshot->selected_index_in_page, 0);
    REQUIRE_EQ(build.snapshot->page_count, 0);
    REQUIRE(build.snapshot->page_words.empty());
}

TEST_CASE(page_builder_sub_pages_use_the_configured_characters_and_carry_no_badge_or_phonetics)
{
    auto list = List({}, 2);
    list.Replace({Word("apple", CandidateSource::EnglishDictionary), Word("中")}, "traditional", false);
    list.PickByAi({"中", "", 0});
    list.ui.items[0].pinyin = "apple";
    typing::PageSettings settings = Settings();
    settings.english_phonetics = true;
    const auto listed = typing::BuildPage(list, typing::Annotations{}, settings);
    REQUIRE(listed.snapshot->page_words == (std::vector<std::wstring>{L"Tapple", L"T\u4e2d"}));
    REQUIRE_EQ(listed.snapshot->page_views[1].badge, std::string(" 〔Jev〕"));
    REQUIRE(listed.phonetic_terms == std::vector<std::string>{"apple"});

    list.EnterDateTimePage("rq", list.ui.items);
    const auto sub = typing::BuildPage(list, typing::Annotations{}, settings);
    REQUIRE(sub.snapshot->page_words == (std::vector<std::wstring>{L"apple", L"\u4e2d"}));
    REQUIRE(sub.snapshot->page_views[1].badge.empty());
    REQUIRE(sub.phonetic_terms.empty());
}

TEST_CASE(page_builder_the_translation_page_carries_no_annotations)
{
    auto list = List({Word("b")}, 2);
    typing::PageSettings settings = Settings();
    settings.helpcode_hints = true;
    settings.helpcode_annotation = [](const std::string &, bool) { return std::string("(h)"); };
    const auto listed = typing::BuildPage(list, typing::Annotations{}, settings);
    REQUIRE_EQ(listed.snapshot->page_views[0].annotation, std::string("(h)"));
    list.EnterTranslationPage({Word("b")});
    const auto translated = typing::BuildPage(list, typing::Annotations{}, settings);
    REQUIRE(translated.snapshot->page_views[0].annotation.empty());
}

TEST_CASE(page_builder_the_expanded_panel_starts_after_the_current_page)
{
    auto list = List({Word("a"), Word("b"), Word("c"), Word("d"), Word("e")}, 2);
    typing::PageSettings settings = Settings();
    settings.expand_panel_open = true;
    const auto page = typing::BuildPage(list, typing::Annotations{}, settings).snapshot;
    REQUIRE_EQ(page->expanded_start, 2);
    REQUIRE(page->expanded_words == (std::vector<std::wstring>{L"c", L"d", L"e"}));
    settings.ui_less = true;
    REQUIRE(typing::BuildPage(list, typing::Annotations{}, settings).snapshot->expanded_words.empty());
}

TEST_CASE(page_builder_badges_each_source_of_a_suggestion)
{
    const std::pair<CandidateSource, std::string> cases[] = {
        {CandidateSource::CloudSuggestion, " ☁️"},       {CandidateSource::AiSuggestion, " ai"},
        {CandidateSource::Generated, " 〔Trigram〕"},   {CandidateSource::Fallback, " 〔Unigram〕"},
        {CandidateSource::NeuralDesktop, " 〔神经D〕"}, {CandidateSource::NeuralKeyboard, " 〔神经K〕"},
        {CandidateSource::Collocation, " col"}};
    typing::PageSettings settings = Settings();
    settings.ai_badge = " ai";
    settings.collocation_badge = " col";
    settings.show_sentence_source_badge = true;
    for (const auto &[source, badge] : cases)
    {
        auto list = List({Word("x", source)}, 2);
        list.ui.items[0].sentence_association = true;
        const auto page = typing::BuildPage(list, typing::Annotations{}, settings).snapshot;
        REQUIRE_EQ(page->page_views[0].badge, badge);
    }
}

TEST_CASE(page_builder_marks_a_corrected_word_only_on_screen_and_shows_readings_for_radical_input)
{
    auto list = List({Word("a")}, 2);
    list.ui.items[0].corrected_from = "q";
    list.ui.items[0].reading = "wu,mu";
    typing::PageSettings settings = Settings();
    settings.show_autocorrect_marker = true;
    const auto corrected = typing::BuildPage(list, typing::Annotations{}, settings).snapshot;
    REQUIRE_EQ(corrected->page_views[0].text, std::string("a*"));
    REQUIRE(corrected->page_words == std::vector<std::wstring>{L"a"});
    settings.radical_composition = true;
    const auto radical = typing::BuildPage(list, typing::Annotations{}, settings).snapshot;
    REQUIRE_EQ(radical->page_views[0].annotation, std::string(" wu / mu"));
}

TEST_CASE(page_builder_shows_the_canonical_spelling_of_a_fuzzy_word_only_when_asked)
{
    auto list = List({WordItem("zan'lue", "战略", 90, CandidateSource::Database, "zhan'lve")}, 2);
    list.ui.items[0].fuzzy = true;
    typing::PageSettings settings = Settings();
    settings.typed_pinyin = "zan'lue";
    const auto plain = typing::BuildPage(list, typing::Annotations{}, settings).snapshot;
    REQUIRE_EQ(plain->page_views[0].text, std::string("战略"));
    settings.show_fuzzy_pinyin_hint = true;
    const auto hinted = typing::BuildPage(list, typing::Annotations{}, settings).snapshot;
    REQUIRE_EQ(hinted->page_views[0].text, std::string("战(zhan)略"));
}

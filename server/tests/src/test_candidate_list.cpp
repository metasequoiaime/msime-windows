#include "typing/candidate_list.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <utility>
#include <vector>

namespace
{
std::vector<WordItem> Words(const std::vector<std::string> &words)
{
    std::vector<WordItem> items;
    for (const auto &word : words)
    {
        WordItem item;
        item.word = word;
        items.push_back(item);
    }
    return items;
}

std::string Listed(const typing::CandidateList &list)
{
    std::string joined;
    for (const auto &item : list.ui.items)
        joined += item.word;
    return joined;
}
} // namespace

TEST_CASE(candidate_list_leaving_the_translation_page_restores_the_page_and_highlight)
{
    typing::CandidateList list;
    list.ui.page_size = 2;
    list.Replace(Words({"a", "b", "c", "d", "e"}), "simplified", false);
    list.ui.page_index = 1;
    list.ui.selected_index_in_page = 1;
    list.ui.selection_started = true;

    list.EnterTranslationPage(Words({"x", "y"}));
    REQUIRE(list.SubPageActive() && list.TranslationPageActive() && !list.DateTimePageActive());
    REQUIRE_EQ(Listed(list), std::string("xy"));
    REQUIRE_EQ(list.ui.page_index, 0);
    REQUIRE(!list.ui.selection_started);

    REQUIRE(list.ExitSubPage());
    REQUIRE(!list.SubPageActive());
    REQUIRE_EQ(Listed(list), std::string("abcde"));
    REQUIRE_EQ(list.ui.page_index, 1);
    REQUIRE_EQ(list.ui.selected_index_in_page, 1);
    REQUIRE(list.ui.selection_started);
    REQUIRE(!list.ExitSubPage());
    REQUIRE_EQ(Listed(list), std::string("abcde"));
}

TEST_CASE(candidate_list_date_time_page_keeps_its_place_when_rebuilt)
{
    typing::CandidateList list;
    list.ui.page_size = 2;
    list.Replace(Words({"a", "b", "c"}), "simplified", false);
    list.ui.selected_index_in_page = 1;

    list.EnterDateTimePage("rq", Words({"1", "2", "3", "4"}));
    REQUIRE_EQ(list.DateTimeKeyword(), std::string("rq"));
    list.ui.page_index = 1;
    list.ui.selected_index_in_page = 1;
    list.RebuildDateTimePage(Words({"4", "3", "2", "1"}));
    REQUIRE_EQ(list.ui.page_index, 1);
    REQUIRE_EQ(list.ui.selected_index_in_page, 1);
    list.RebuildDateTimePage(Words({"4"}));
    REQUIRE_EQ(list.ui.page_index, 0);

    REQUIRE(list.ExitSubPage());
    REQUIRE(list.DateTimeKeyword().empty());
    REQUIRE_EQ(Listed(list), std::string("abc"));
    REQUIRE_EQ(list.ui.selected_index_in_page, 1);
}

TEST_CASE(candidate_list_a_dropped_sub_page_is_not_restored)
{
    typing::CandidateList list;
    list.Replace(Words({"a"}), "simplified", false);
    list.EnterTranslationPage(Words({"x"}));
    list.AbandonDateTimePage();
    REQUIRE(list.TranslationPageActive());
    list.DropSubPage();
    REQUIRE(!list.SubPageActive());
    REQUIRE(!list.ExitSubPage());
    REQUIRE_EQ(Listed(list), std::string("x"));

    list.EnterDateTimePage("rq", Words({"1"}));
    list.AbandonDateTimePage();
    REQUIRE(!list.SubPageActive());
    REQUIRE(!list.ExitSubPage());
}

TEST_CASE(candidate_list_changing_characters_keeps_the_highlight_and_a_new_list_forgets_it)
{
    typing::CandidateList list;
    list.ui.page_size = 5;
    auto head = Words({"a", "b"});
    head[0].output_text = "A1";
    auto spelling = head[0];
    spelling.output_text = "A2";
    spelling.variant_rank = 1;
    head.insert(head.begin() + 1, spelling);
    list.Replace(head, "traditional", true);
    list.ui.selected_index_in_page = 1;
    list.ui.selection_started = true;

    list.ChangeCharacterSet("simplified", [](std::vector<WordItem> items) { return items; });
    REQUIRE_EQ(list.CharacterSet(), std::string("simplified"));
    REQUIRE_EQ(Listed(list), std::string("ab"));
    REQUIRE_EQ(list.ui.selected_index_in_page, 0);
    REQUIRE(list.ui.selection_started);
    REQUIRE(list.CarriedHighlight().has_value());
    list.ChangeCharacterSet("traditional", [&](std::vector<WordItem>) { return head; });
    REQUIRE_EQ(list.ui.selected_index_in_page, 1);

    list.Replace(Words({"a"}), "simplified", false);
    REQUIRE(!list.CarriedHighlight());
}

TEST_CASE(candidate_list_shows_a_merged_list_from_its_first_item)
{
    typing::CandidateList list;
    list.ui.page_size = 2;
    list.Replace(Words({"a", "b", "c"}), "simplified", false);
    list.ui.page_index = 1;
    list.ui.selected_index_in_page = 1;
    list.ui.selection_started = true;
    list.ui.items.push_back(Words({"d"}).front());
    list.ui.page_words = {L"c"};
    list.ShowFromFirstPage();
    REQUIRE_EQ(list.ui.item_total_count, 4);
    REQUIRE_EQ(list.ui.page_index, 0);
    REQUIRE_EQ(list.ui.selected_index_in_page, 0);
    REQUIRE(list.ui.page_words.empty());
    REQUIRE(list.ui.selection_started);
}

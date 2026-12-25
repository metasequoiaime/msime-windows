#include "ipc/candidate_choice.h"
#include "tests/includes/test_framework.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
using FanyImeIpc::ActOnSeenPage;
using FanyImeIpc::CandidatePage;
using FanyImeIpc::CandidatePages;
using FanyImeIpc::UiActionTarget;
using FanyImeIpc::ZhuyinSelectionIndex;

struct Surface : CandidatePages::SurfacePort
{
    bool is_visible = false;
    bool is_uiless = false;
    void publish(const CandidatePage &) override
    {
    }
    void request_show() override
    {
    }
    void hide() override
    {
        is_visible = false;
    }
    bool visible() const override
    {
        return is_visible;
    }
    bool uiless() const override
    {
        return is_uiless;
    }
};

std::vector<WordItem> Items(const std::vector<std::wstring> &words)
{
    std::vector<WordItem> items;
    for (const auto &word : words)
    {
        WordItem item;
        for (const wchar_t unit : word)
            item.word += static_cast<char>(unit);
        items.push_back(item);
    }
    return items;
}

std::wstring Word(const WordItem &item)
{
    return std::wstring(item.word.begin(), item.word.end());
}

// 工作线程的活列表停在 words 的第 page_index 页。
Global::CandidateUiState Live(const std::vector<std::wstring> &words, int page_size = 2, int page_index = 0)
{
    Global::CandidateUiState ui;
    ui.page_size = page_size;
    ui.set_items(Items(words));
    ui.page_index = page_index;
    for (int i = ui.current_page_start(); i < ui.current_page_start() + ui.current_page_count(); ++i)
    {
        ui.page_words.push_back(words[static_cast<std::size_t>(i)]);
        ui.page_glosses.push_back(L"g-" + words[static_cast<std::size_t>(i)]);
    }
    return ui;
}

CandidatePage Page(const std::string &input, const Global::CandidateUiState &ui)
{
    auto snapshot = std::make_shared<Global::CandidatePageSnapshot>();
    snapshot->page_words = ui.page_words;
    snapshot->page_glosses = ui.page_glosses;
    snapshot->page_index = ui.page_index;
    snapshot->page_start = ui.current_page_start();
    snapshot->selected_index_in_page = ui.selected_index_in_page;
    CandidatePage page;
    page.input = input;
    page.layout_epoch = 1;
    page.page_size = ui.page_size;
    page.snapshot = snapshot;
    page.items = std::make_shared<const std::vector<WordItem>>(ui.items);
    return page;
}

struct Screen
{
    Surface surface;
    CandidatePages pages;

    explicit Screen(std::chrono::milliseconds wait = std::chrono::milliseconds{0}) : pages{surface, wait}
    {
    }

    // 发布并画出一页，返回它的代次。
    std::uint64_t Paint(const std::string &input, const Global::CandidateUiState &ui, int shown = -1)
    {
        pages.Publish(Page(input, ui));
        const auto generation = pages.PublishedGeneration();
        surface.is_visible = true;
        pages.Painted(generation, true, shown);
        return generation;
    }
};

TEST_CASE(CandidateChoiceKeyActionsUseThePageOnScreen)
{
    Screen screen;
    auto seen = Live({L"a", L"b", L"c", L"d"}, 2, 1);
    seen.selected_index_in_page = 1;
    screen.Paint("ni", seen);
    const auto live = Live({L"x", L"y", L"z", L"w"}, 2);
    screen.pages.Publish(Page("ni", live));

    const auto acting = ActOnSeenPage(screen.pages, live);
    REQUIRE_EQ(acting.words, (std::vector<std::wstring>{L"c", L"d"}));
    REQUIRE_EQ(acting.glosses, (std::vector<std::wstring>{L"g-c", L"g-d"}));
    REQUIRE_EQ(acting.selected, 1);
    REQUIRE_EQ(acting.page_index, 1);
    REQUIRE_EQ(Word(*acting.Item(1)), std::wstring(L"d"));
    REQUIRE_EQ(Word(acting.items->front()), std::wstring(L"a"));
}

TEST_CASE(CandidateChoiceKeyActionsStopAtTheSlotsActuallyDrawn)
{
    Screen screen;
    auto seen = Live({L"a", L"b", L"c"}, 3);
    seen.selected_index_in_page = 2;
    screen.Paint("ni", seen, 2);
    const auto acting = ActOnSeenPage(screen.pages, seen);
    REQUIRE_EQ(acting.words.size(), 2u);
    REQUIRE_EQ(acting.selected, 1);
    REQUIRE(acting.Item(2) == nullptr);
}

TEST_CASE(CandidateChoiceKeyActionsUseTheLiveListWhenNothingWasSeen)
{
    const auto live = Live({L"x", L"y"});
    const auto old = Live({L"a", L"b"});

    Screen neverPainted;
    neverPainted.pages.Publish(Page("ni", old));
    REQUIRE_EQ(ActOnSeenPage(neverPainted.pages, live).words, live.page_words);

    Screen otherInput;
    otherInput.Paint("n", old);
    otherInput.pages.Publish(Page("ni", live));
    REQUIRE_EQ(ActOnSeenPage(otherInput.pages, live).words, live.page_words);

    Screen uiless;
    uiless.Paint("ni", old);
    uiless.surface.is_uiless = true;
    REQUIRE_EQ(ActOnSeenPage(uiless.pages, live).words, live.page_words);
}

TEST_CASE(CandidateChoiceMenuActsOnTheWordThatWasClicked)
{
    Screen screen;
    const auto generation = screen.Paint("ni", Live({L"a", L"b"}));
    const auto live = Live({L"x", L"y"});
    screen.pages.Publish(Page("ni", live));
    REQUIRE_EQ(Word(*UiActionTarget(screen.pages, live, generation, 2)), std::wstring(L"b"));
    screen.Paint("ni", live);
    REQUIRE_EQ(Word(*UiActionTarget(screen.pages, live, generation, 2)), std::wstring(L"b"));
}

TEST_CASE(CandidateChoiceMenuCountsFromTheStartOfThePageOnScreen)
{
    Screen screen;
    const auto seen = Live({L"a", L"b", L"c", L"d", L"e", L"f"}, 2, 2);
    const auto generation = screen.Paint("ni", seen);
    REQUIRE_EQ(Word(*UiActionTarget(screen.pages, seen, generation, 2)), std::wstring(L"f"));
}

TEST_CASE(CandidateChoiceKeyActionsWaitForThePageBeingPainted)
{
    Screen screen{std::chrono::seconds{5}};
    auto ui = Live({L"a", L"b"});
    screen.Paint("ni", ui);
    ui.selected_index_in_page = 1;
    screen.pages.Publish(Page("ni", ui));
    const auto generation = screen.pages.PublishedGeneration();
    std::thread painter([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
        screen.pages.Painted(generation, true);
    });
    const auto acting = ActOnSeenPage(screen.pages, ui);
    painter.join();
    REQUIRE_EQ(acting.selected, 1);
}

TEST_CASE(CandidateChoiceMenuRefusesAPageThatNoLongerMatches)
{
    Screen screen;
    const auto generation = screen.Paint("ni", Live({L"a", L"b", L"c"}, 3), 2);
    const auto live = Live({L"x", L"y", L"z"}, 3);
    REQUIRE(!UiActionTarget(screen.pages, live, generation, 3).has_value());
    REQUIRE(!UiActionTarget(screen.pages, live, generation + 7, 1).has_value());
    screen.pages.Publish(Page("nih", live));
    REQUIRE(!UiActionTarget(screen.pages, live, generation, 1).has_value());
    screen.pages.Hide();
    screen.pages.Publish(Page("ni", live));
    REQUIRE(!UiActionTarget(screen.pages, live, generation, 1).has_value());
}

TEST_CASE(CandidateChoiceMenuUsesTheLiveListWhenNothingWasEverPainted)
{
    Screen screen;
    const auto live = Live({L"x", L"y"});
    REQUIRE_EQ(Word(*UiActionTarget(screen.pages, live, 0, 2)), std::wstring(L"y"));
}

TEST_CASE(CandidateChoiceZhuyinNumberFollowsPagesThatFitFewerCandidates)
{
    const std::vector<std::wstring> words{L"a", L"b", L"c", L"d", L"e", L"f", L"g", L"h", L"i", L"j", L"k", L"l"};
    Global::CandidateUiState ui;
    ui.page_size = 8;
    ui.set_items(Items(words));
    REQUIRE(ui.note_page_fit(0, 5));
    ui.page_index = 1;
    ui.page_words = {L"f", L"g", L"h", L"i", L"j", L"k", L"l"};

    Screen screen;
    REQUIRE_EQ(ZhuyinSelectionIndex(ActOnSeenPage(screen.pages, ui), 0).value_or(99), 5u);
    screen.Paint("ni", ui, 3);
    const auto acting = ActOnSeenPage(screen.pages, ui);
    REQUIRE_EQ(ZhuyinSelectionIndex(acting, 2).value_or(99), 7u);
    REQUIRE(!ZhuyinSelectionIndex(acting, 3).has_value());
}
} // namespace

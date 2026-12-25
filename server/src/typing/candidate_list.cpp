#include "typing/candidate_list.h"

#include <utility>

namespace typing
{
void CandidateList::Replace(std::vector<WordItem> items, std::string listed_character_set, bool spelled)
{
    character_set_ = std::move(listed_character_set);
    carried_highlight_.reset();
    spelled_by_character_set_ = spelled;
    ui.set_items(std::move(items));
}

// 只换当前列表的写法，不重新组页：翻页扩展出的候选、已插入的云候选、混输结果按原来的先后顺序留着；AI
// 候选按归一化规则重摆。
// 写法全归列表里别的底词的候选（「余」「馀」同在列表时的「馀」）切到繁体时挂在前面的组首上（排在最前时挂在
// 归属底词的组首上），切回简体时收拢后放回组首后面，不丢。高亮落在切换前那种写法上：切到简体时带出那种写法
// （CandidateList::CarriedHighlight），切回繁体时找回它；组里没有它、或新列表里没有那个底词时，落在组首或第一页
// 第一项。
void CandidateList::ChangeCharacterSet(std::string character_set,
                                       const std::function<std::vector<WordItem>(std::vector<WordItem>)> &expand)
{
    character_set_ = std::move(character_set);
    // 没有按字形展开过写法的列表原样留着，显示时按新字形逐项转换（CandidateOutputText）。
    if (!spelled_by_character_set_)
        return;
    const size_t highlighted_index = static_cast<size_t>(ui.current_page_start() + ui.selected_index_in_page);
    const bool selection_started = ui.selection_started;
    auto respelled = FanyImeIpc::RespellCandidateList(std::move(ui.items), highlighted_index, ui.page_size, expand,
                                                      carried_highlight_);
    carried_highlight_ = std::move(respelled.carried);
    ui.set_items(std::move(respelled.items));
    ui.page_index = respelled.highlight.page_index;
    ui.selected_index_in_page = respelled.highlight.index_in_page;
    ui.selection_started = selection_started;
}

const std::string &CandidateList::CharacterSet() const
{
    return character_set_;
}

const std::optional<FanyImeIpc::CarriedHighlightSpelling> &CandidateList::CarriedHighlight() const
{
    return carried_highlight_;
}

void CandidateList::NoteMixedRows(std::string input)
{
    mixed_rows_input_ = std::move(input);
}

const std::string &CandidateList::MixedRowsInput() const
{
    return mixed_rows_input_;
}

void CandidateList::PickByAi(AiPick pick)
{
    ai_pick_ = std::move(pick);
}

void CandidateList::DropAiPick()
{
    ai_pick_ = {};
}

const AiPick &CandidateList::AiPicked() const
{
    return ai_pick_;
}

void CandidateList::ShowFromFirstPage()
{
    ui.item_total_count = static_cast<int>(ui.items.size());
    ui.page_index = 0;
    ui.select_first_on_page();
    ui.clear_page();
}

bool CandidateList::SubPageActive() const
{
    return sub_page_ != SubPage::None;
}

bool CandidateList::TranslationPageActive() const
{
    return sub_page_ == SubPage::Translation;
}

bool CandidateList::DateTimePageActive() const
{
    return sub_page_ == SubPage::DateTime;
}

const std::string &CandidateList::DateTimeKeyword() const
{
    return date_time_keyword_;
}

void CandidateList::EnterTranslationPage(std::vector<WordItem> items)
{
    SaveListedPage();
    ui.set_items(std::move(items));
    sub_page_ = SubPage::Translation;
}

void CandidateList::EnterDateTimePage(std::string keyword, std::vector<WordItem> items)
{
    SaveListedPage();
    ui.set_items(std::move(items));
    sub_page_ = SubPage::DateTime;
    date_time_keyword_ = std::move(keyword);
}

void CandidateList::RebuildDateTimePage(std::vector<WordItem> items)
{
    const int page_index = ui.page_index;
    const int selected_index = ui.selected_index_in_page;
    ui.set_items(std::move(items));
    if (page_index > 0 && ui.page_start(page_index) < static_cast<int>(ui.items.size()))
    {
        ui.page_index = page_index;
    }
    ui.selected_index_in_page = selected_index;
}

bool CandidateList::ExitSubPage()
{
    if (!SubPageActive())
    {
        return false;
    }
    sub_page_ = SubPage::None;
    date_time_keyword_.clear();
    ui.set_items(std::move(saved_.items));
    ui.page_index = saved_.page_index;
    ui.selected_index_in_page = saved_.selected_index;
    ui.selection_started = saved_.selection_started;
    saved_ = {};
    return true;
}

void CandidateList::AbandonDateTimePage()
{
    if (DateTimePageActive())
    {
        DropSubPage();
    }
}

void CandidateList::DropSubPage()
{
    sub_page_ = SubPage::None;
    date_time_keyword_.clear();
    saved_ = {};
}

void CandidateList::SaveListedPage()
{
    saved_ = {ui.items, ui.page_index, ui.selected_index_in_page, ui.selection_started};
}
} // namespace typing

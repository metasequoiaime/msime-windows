#pragma once

#include "global/globals.h"
#include "ipc/traditional_variant_expansion_policy.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace typing
{
struct AiPick
{
    std::string word;
    std::string identity;
    std::uint64_t generation = 0;
};

class CandidateList
{
  public:
    Global::CandidateUiState ui;

    void Replace(std::vector<WordItem> items, std::string listed_character_set, bool spelled);
    void ChangeCharacterSet(std::string character_set,
                            const std::function<std::vector<WordItem>(std::vector<WordItem>)> &expand);
    void ShowFromFirstPage();

    const std::string &CharacterSet() const;
    const std::optional<FanyImeIpc::CarriedHighlightSpelling> &CarriedHighlight() const;

    void NoteMixedRows(std::string input);
    const std::string &MixedRowsInput() const;

    void PickByAi(AiPick pick);
    void DropAiPick();
    const AiPick &AiPicked() const;

    bool SubPageActive() const;
    bool TranslationPageActive() const;
    bool DateTimePageActive() const;
    const std::string &DateTimeKeyword() const;

    void EnterTranslationPage(std::vector<WordItem> items);
    void EnterDateTimePage(std::string keyword, std::vector<WordItem> items);
    void RebuildDateTimePage(std::vector<WordItem> items);
    bool ExitSubPage();
    void AbandonDateTimePage();
    void DropSubPage();

  private:
    enum class SubPage
    {
        None,
        Translation,
        DateTime,
    };

    struct Saved
    {
        std::vector<WordItem> items;
        int page_index = 0;
        int selected_index = 0;
        bool selection_started = false;
    };

    void SaveListedPage();

    std::string character_set_;
    bool spelled_by_character_set_ = false;
    std::optional<FanyImeIpc::CarriedHighlightSpelling> carried_highlight_;
    // ui.items 里的混输行属于哪次输入。不合进来的重建会把这些行一并丢掉，所以行在、且这里等于当前输入，
    // 就说明它们是为当前输入查出来的。
    std::string mixed_rows_input_;
    AiPick ai_pick_;
    SubPage sub_page_ = SubPage::None;
    std::string date_time_keyword_;
    Saved saved_;
};
} // namespace typing

#pragma once

#include "global/globals.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/traditional_variant_expansion_policy.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
// 判定界面独有来源的 IsUiOnlyCandidateSource 在 traditional_variant_expansion_policy.h，挂项时也要用。

// Session expansion rebuilds local candidates; asynchronous results only live in the UI list.
// Quick phrases are rebuilt by the caller, so carry over only asynchronous sources, deduplicating
// against the expanded list before applying the same ordering policy as worker callbacks.
// Returns false when no visible candidate was appended during selection; hung items may still change.
inline bool SetExpandedCandidatesKeepingPagePosition(Global::CandidateUiState &ui, std::vector<WordItem> expanded,
                                                     const EnglishPlacement &english_placement = {})
{
    // 精确英文命中且有简拼/不完整输入时整句猜测已从列表里隐藏；选词中只追加不重排的分支不会走归一化，
    // 扩展重查出来的整句在这里一并挡掉，否则翻到后面又会看到它们。完整拼音输入的整句是正常候选，不挡。
    // 英文（异步候选）只在 ui.items 里，判据从那里取。
    if (english_placement.hide_guessed_sentences && HasExactEnglishCandidate(ui.items, english_placement))
        HideGuessedSentences(expanded);

    if (ui.selection_started)
    {
        // 翻页扩展只追加尚未显示的候选。引擎可能已经有新的重排结果，不能挪动用户正在选的项。
        // 扩展结果是整份本地候选，按「词 + 拼音 + 来源 + 写法」逐条抵掉已显示的那些：同字不同音、
        // 快捷短语与词库同字、同一底词的不同繁体写法都是各自独立的候选，不能只按字去重。界面独有的
        // 异步候选扩展里重建不出来，和非选词路径一样按字挡掉与它同字的本地候选。
        // 两个底词撞写法时归属按整张列表定（见 ExpandTraditionalVariants）：整份候选里多出一个先前没显示的
        // 底词，一种已显示的写法可能改归它，例如追加批里的「著」收回「着」组的台湾写法「著」、排在「臺」词条
        // 前面的「台」收回「臺」。已显示的项不撤，所以新项的写法已经属于列表里另一个底词时，这一项不占列表的一项，
        // 挂到追加完之后列表最后一个组首上；每种写法在列表里只属于一个底词。被抵掉的已显示项挂着的项，同样挂到
        // 那个组首上。挂上去时身份已在列表里（顶层或挂着的项）的不再挂。
        // 追加的项按组从 0 起重新编号（组以展开结果里 variant_rank 为 0 的项开头），被抵掉或挂走的项不占序号，
        // 组首是这一组剩下的第一种写法。
        // 一组通常不会前半已显示、后半是新项：已显示项的写法只看它自己的底词、来源、地区与写法记录，与列表里
        // 还有谁无关，选词期间也不并入异步候选，所以它在追加批里多出的写法一定已显示在别的底词下：这一项挂上去时
        // 身份已在列表里，不再挂，等于丢掉。
        // 例外是写法记录在两批展开之间变了（选词的写入在写线程上排队，一次展开的查询预算也可能用尽）：
        // 记住的写法作为新的一组追加到列表末尾，下一次组页整份重建时恢复。
        // 本形项只在列表齐了的那一批出现，排在扩展结果末尾；这种写法已经显示、或同字有界面独有候选时丢掉。
        const auto identity = [](const WordItem &item) {
            return item.word + '\x1f' + item.pinyin + '\x1f' + std::to_string(static_cast<int>(item.source)) + '\x1f' +
                   item.output_text;
        };
        std::unordered_map<std::string, int> shown;
        std::unordered_set<std::string> ui_only_words;
        // 列表里每种写法（output_text）属于哪个底词。
        std::unordered_map<std::string, std::string> spelling_owners;
        for (const auto &candidate : ui.items)
        {
            ++shown[identity(candidate)];
            if (IsUiOnlyCandidateSource(candidate.source))
                ui_only_words.insert(candidate.word);
            if (!candidate.output_text.empty())
                spelling_owners.emplace(candidate.output_text, candidate.word);
        }
        const size_t size_before = ui.items.size();
        // 当前这组写法里下一个追加项的序号；展开结果里 variant_rank 为 0 的项开始新的一组。
        int next_rank_in_group = 0;
        std::vector<WordItem> hang_candidates;
        for (auto &candidate : expanded)
        {
            if (candidate.variant_rank == 0)
                next_rank_in_group = 0;
            const auto it = shown.find(identity(candidate));
            if (it != shown.end() && it->second > 0)
            {
                --it->second;
                for (auto &hung : candidate.attached_items)
                    hang_candidates.push_back(std::move(hung));
                continue;
            }
            if (candidate.native_form)
            {
                if (ui_only_words.count(candidate.word) == 0 &&
                    spelling_owners.emplace(candidate.output_text, candidate.word).second)
                    ui.items.push_back(std::move(candidate));
                continue;
            }
            if (ui_only_words.count(candidate.word) != 0)
            {
                // 这一项被同字的界面独有候选挡掉，它挂着的项不能跟着丢。
                for (auto &hung : candidate.attached_items)
                    hang_candidates.push_back(std::move(hung));
                continue;
            }
            if (!candidate.output_text.empty())
            {
                const auto owner = spelling_owners.emplace(candidate.output_text, candidate.word).first;
                if (owner->second != candidate.word)
                {
                    candidate.output_text.clear();
                    candidate.variant_rank = 0;
                    hang_candidates.push_back(std::move(candidate));
                    continue;
                }
            }
            candidate.variant_rank = next_rank_in_group++;
            ui.items.push_back(std::move(candidate));
        }
        HangOnLastGroupHead(ui.items, std::move(hang_candidates));
        if (ui.items.size() == size_before)
            return false;
        ui.item_total_count = static_cast<int>(ui.items.size());
        ui.clear_page();
        return true;
    }
    // 扩展结果里的字，连同挂着的项：挂着的本地项收拢后会放回列表，同字的界面独有候选再带过来就会重复。
    std::unordered_set<std::string> expanded_words;
    const auto collect_words = [&](const auto &self, const std::vector<WordItem> &items) -> void {
        for (const auto &item : items)
        {
            expanded_words.insert(item.word);
            self(self, item.attached_items);
        }
    };
    collect_words(collect_words, expanded);
    for (const auto &candidate : ui.items)
    {
        if (IsUiOnlyCandidateSource(candidate.source) && expanded_words.insert(candidate.word).second)
        {
            WordItem kept = candidate;
            kept.attached_items.clear();
            expanded.push_back(std::move(kept));
        }
    }
    NormalizeMixedCandidateOrder(expanded, 1, english_placement);
    const int current_page = ui.page_index;
    const int current_selection = ui.selected_index_in_page;
    // 横排固定宽度量出的各页个数决定了当前页从哪儿开始，留着它当前页才不会挪位。
    std::vector<int> fitted_counts = std::move(ui.fitted_counts);
    ui.set_items(std::move(expanded));
    ui.page_index = current_page;
    ui.selected_index_in_page = current_selection;
    ui.fitted_counts = std::move(fitted_counts);
    return true;
}
} // namespace FanyImeIpc

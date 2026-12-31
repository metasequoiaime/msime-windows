#pragma once

#include "global/globals.h"
#include "ipc/window_phase.h"
#include "typing/composition_view.h"
#include "utils/common_utils.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace FanyImeIpc
{
// Aux 管道 CandidateState 的回复：实测工具用它读当前候选，不必看截图。格式见 engine/contracts/README.md。
struct CandidateStateSource
{
    const typing::CompositionView &composition;
    const Global::CandidatePageSnapshot &page;
    WindowPhase phase = WindowPhase::Hidden;
    std::uint64_t painted_generation = 0;
    // 候选属于哪个输入框：高 32 位是宿主进程号。
    std::uint64_t client_id = 0;
    // StatusSnapshot 的位：1 中文标点，2 全角，4 中文或日文，8 大写锁定；-1 表示还没有收到过。
    int status = -1;
    bool english_candidates = false;
};

inline const char *WindowPhaseName(WindowPhase phase)
{
    switch (phase)
    {
    case WindowPhase::AwaitingAnchor:
        return "awaiting_anchor";
    case WindowPhase::Shown:
        return "shown";
    case WindowPhase::PaintFailed:
        return "paint_failed";
    default:
        return "hidden";
    }
}

inline std::string BuildCandidateStateReply(const CandidateStateSource &source)
{
    const auto &page = source.page;
    nlohmann::json candidates = nlohmann::json::array();
    for (std::size_t i = 0; i < page.page_words.size(); ++i)
    {
        nlohmann::json item = {{"text", wstring_to_string(page.page_words[i])}};
        if (i < page.page_views.size())
        {
            const auto &view = page.page_views[i];
            item["shown"] = view.text;
            item["annotation"] = view.annotation;
            item["badge"] = view.badge;
            item["translation"] = view.translation;
            item["phonetic"] = view.phonetic;
            item["fixed"] = view.fixed_position;
        }
        candidates.push_back(std::move(item));
    }
    nlohmann::json reply = {
        {"version", 1},
        {"visible", IsOnScreen(source.phase)},
        {"phase", WindowPhaseName(source.phase)},
        {"generation", page.generation},
        {"painted_generation", source.painted_generation},
        {"client_pid", source.client_id >> 32},
        {"raw", source.composition.raw_input_with_cases},
        {"segmented", source.composition.segmented_pinyin},
        {"picked", source.composition.word_prefix},
        {"caret", source.composition.caret_position},
        {"selected", page.selected_index_in_page},
        {"page", page.page_index},
        {"page_count", page.page_count},
        {"has_previous_page", page.has_previous_page},
        {"has_next_page", page.has_next_page},
        {"letter_labels", page.letter_labels},
        {"candidates", std::move(candidates)},
        {"english_candidates", source.english_candidates},
        {"mode", nullptr},
    };
    if (source.status >= 0)
        reply["mode"] = {{"ime_open", (source.status & 4) != 0},
                         {"full_width", (source.status & 2) != 0},
                         {"native_punctuation", (source.status & 1) != 0},
                         {"caps_lock", (source.status & 8) != 0}};
    return reply.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}
} // namespace FanyImeIpc
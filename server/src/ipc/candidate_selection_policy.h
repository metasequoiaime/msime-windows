#pragma once

#include "engine/core/word_item.h"
#include "engine/local_modes/date_time_query.h"
#include "ai/ai_candidate_position.h"
#include "ipc/candidate_text_policy.h"
#include "ordinary_slot_placement_policy.h"
#include "original_input_candidate_policy.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
// Cloud candidates already represent a complete result for the current
// query.  They must not turn a shorter cloud query into word-creation mode.
constexpr bool ShouldEnterCreatingWord(CandidateSource source, bool continues_composition) noexcept
{
    return continues_composition && source != CandidateSource::CloudSuggestion;
}

// 整句落库的长度上限，对标词库里短语自身的上限
// （quanpin::WordLatticeOptions::max_phrase_syllables）。再长的整句只是这一次输入
// 的产物，落库除了撑大用户词库没有别的作用。
constexpr size_t kMaxLearnedSentenceSyllables = 7;

inline size_t CountCanonicalSyllables(const std::string &canonical_pinyin) noexcept
{
    if (canonical_pinyin.empty())
    {
        return 0;
    }
    return 1 + static_cast<size_t>(std::count(canonical_pinyin.begin(), canonical_pinyin.end(), '\''));
}

// 猜出来的整句来源：词格 Generated、Google 解码器 Fallback，神经整句
// NeuralDesktop / NeuralKeyboard，以及 octagram 语法模型重排的 Collocation。
// 它们都不是词库里已有的行，落库/学习判定同类处理。
constexpr bool IsGuessedSentenceSource(CandidateSource source) noexcept
{
    return source == CandidateSource::Generated || source == CandidateSource::Fallback ||
           source == CandidateSource::NeuralDesktop || source == CandidateSource::NeuralKeyboard ||
           source == CandidateSource::Collocation;
}

// 整句候选独立上屏——不接在造词前缀后面、自己就是整条输入——时是否该落库。该落：整句是
// 猜出来的，词库里没有它那一行，调频改的是已有的行，改不到它。不落库的话用户选多少次，
// 下次它仍然要靠猜，也仍然排在词库里那条同音短语后面。
inline bool ShouldStoreStandaloneSentence(CandidateSource source,
                                          const std::string &candidate_canonical_pinyin) noexcept
{
    if (!IsGuessedSentenceSource(source))
    {
        return false;
    }
    const size_t syllables = CountCanonicalSyllables(candidate_canonical_pinyin);
    return syllables > 0 && syllables <= kMaxLearnedSentenceSyllables;
}

// Special candidates commit through an early return in ProcessSelectionKey,
// before the creating-word completion block that normally persists a composed
// phrase.  A lattice whole-sentence candidate therefore has to be stored at
// that early return instead, in both shapes it can take:
//   - 它接在造词前缀后面、结束一段造词时，前后两段都要有 canonical quanpin，否则
//     拼不出完整读音。这一支的长度由用户一段段选出来，维持原样不设上限；
//   - 它自己就是整条输入时，按 ShouldStoreStandaloneSentence 判定。
inline bool ShouldStoreEarlyReturnPhrase(CandidateSource source, bool creating_word_active,
                                         const std::string &prefix_canonical_pinyin,
                                         const std::string &candidate_canonical_pinyin) noexcept
{
    // 与词格 Generated 同一支：神经整句与语法模型重排句同样带 canonical quanpin，可以结束
    // 一段造词或独立上屏。Google Fallback 沿用旧语义仍不走这条造词落库路径。
    const bool early_return_source = source == CandidateSource::Generated || source == CandidateSource::NeuralDesktop ||
                                     source == CandidateSource::NeuralKeyboard ||
                                     source == CandidateSource::Collocation;
    if (!early_return_source || candidate_canonical_pinyin.empty())
    {
        return false;
    }
    if (!creating_word_active)
    {
        return ShouldStoreStandaloneSentence(source, candidate_canonical_pinyin);
    }
    return !prefix_canonical_pinyin.empty();
}

/** 提前返回分支要落库的一条词：pinyin 是 canonical 全拼，word 是简体底词。 */
struct EarlyReturnPhrase
{
    std::string pinyin;
    std::string word;
};

/**
 * 提前返回分支落库的词（何时落库见 ShouldStoreEarlyReturnPhrase）：读音是造词前缀与候选两段 canonical
 * 全拼的拼接，前缀为空时只取候选的；词是两段的简体底词拼接。屏幕上显示的繁体写法不进用户词库。
 */
inline EarlyReturnPhrase EarlyReturnPhraseToStore(const std::string &prefix_canonical_pinyin, const ChosenText &prefix,
                                                  const std::string &candidate_canonical_pinyin,
                                                  const ChosenText &candidate)
{
    // 前缀为空时不能带上那个分隔符，'na'yi'tiao 这种前导撇号会让整条读音作废。
    std::string pinyin = prefix_canonical_pinyin.empty() ? candidate_canonical_pinyin
                                                         : prefix_canonical_pinyin + "'" + candidate_canonical_pinyin;
    return {std::move(pinyin), prefix.word + candidate.word};
}

// 异步候选的槽位按普通候选数，快捷短语不占槽位，同一底词的繁体写法（variant_rank > 0 的项）
// 也不另占槽位：越过 count 个普通候选后，先越过最后那个候选剩下的写法，再越过紧跟着的整组
// 快捷短语，所以同一位置上快捷短语排在异步候选前面，写法组与快捷短语组都不会被拆开。
inline size_t IndexAfterLocalCandidates(const std::vector<WordItem> &items, size_t count)
{
    size_t index = 0;
    for (size_t counted = 0; index < items.size() && counted < count; ++index)
    {
        if (items[index].source != CandidateSource::QuickPhrase && items[index].variant_rank == 0)
            ++counted;
    }
    while (index < items.size() && items[index].variant_rank > 0)
        ++index;
    while (index < items.size() && items[index].source == CandidateSource::QuickPhrase)
        ++index;
    return index;
}

// 中英混输里首个英文候选该排在哪。英文词库和中文词库的权重不在一个量纲上，不能拿来比大小
// （曾经英文调频写成「全表最高 + 1000」，选一次 zaire 就永久压过「在」），位置只由这里决定：
//   slot           按输入学到的槽位（user_dictionary::english_slot）：它在列表里的下标，0 是首位。
//                  没学过时用默认位置。
//   require_exact  输入能读成拼音时置位：和输入完全相同的英文词优先占槽位，默认紧跟第一个中文
//                  候选；没有精确匹配时由最前的补全词（zai → zaire）占槽位，默认退到首页末位。
//   hide_guessed_sentences 输入含简拼或没打完的音节时置位：精确英文命中时隐藏整句猜测。完整拼音输入的
//                  整句是正常候选，不能因为同一串字符恰好也是英文词就删掉。
//   input          小写的当前输入，用来认精确匹配。
//   page_size      每页候选数，给补全词的默认位置、槽位上限、首个 emoji 与字母词、首个符号的位置用；
//                  0 表示不限。
//   first_page_count 首页最多显示几个英文词，落在首页的固定英文也算在内，但占槽位的英文总留一个；
//                  默认仍为一个，不挤掉英文前面的中文首选、日期、云、AI 候选或首页 emoji。
//   ai_position    AI 联想候选的位置。second 紧跟首个中文候选（有云时在云后，没有云时在英文后）；
//                  page_end 放在首页最后一个普通候选的位置，首页末格是 emoji 时紧挨 emoji 前面，首页没有
//                  合法位置时排到第二页，见 PlaceAtFirstPageEnd。
struct EnglishPlacement
{
    std::optional<size_t> slot;
    bool require_exact = false;
    bool hide_guessed_sentences = false;
    std::string input;
    size_t page_size = 0;
    size_t first_page_count = 1;
    AiAssistant::CandidatePosition ai_position = AiAssistant::CandidatePosition::Second;
};

inline bool IsExactEnglishMatch(const WordItem &item, const EnglishPlacement &placement)
{
    return item.source == CandidateSource::EnglishDictionary && item.pinyin == placement.input;
}

// 当前列表里有没有与整串输入完全相同的英文词。英文是异步插进来的，首次组页时 input 为空；
// 只要有一个（包括用户固定了位置的），就算这次输入有有效英文。
inline bool HasExactEnglishCandidate(const std::vector<WordItem> &items, const EnglishPlacement &english_placement)
{
    return !english_placement.input.empty() && std::any_of(items.begin(), items.end(), [&](const WordItem &item) {
        return IsExactEnglishMatch(item, english_placement);
    });
}

// 整句是猜出来的，词库里没有它那一行；输入整串正好是一个英文词时，留着它只会排在英文前后诱使误选。
// 只认 sentence_association，不按来源一刀切（Generated 还用于简拼展开、纠错等非整句候选）；用户显式
// 固定了位置的候选不动。
inline void HideGuessedSentences(std::vector<WordItem> &items)
{
    items.erase(
        std::remove_if(items.begin(), items.end(),
                       [](const WordItem &item) { return item.sentence_association && item.fixed_position == 0; }),
        items.end());
}

// 占着英文槽位的那个候选在列表里的下标；没有未固定位置的英文时为空。
// NormalizeMixedCandidateOrder 不让固定了位置的英文占槽位，并把占槽位的英文放在其余未固定的英文前面，
// 所以列表里第一个未固定的英文就是它。
inline std::optional<size_t> SlottedEnglishIndex(const std::vector<WordItem> &items)
{
    const auto english = std::find_if(items.begin(), items.end(), [](const WordItem &item) {
        return item.source == CandidateSource::EnglishDictionary && item.fixed_position == 0;
    });
    if (english == items.end())
        return std::nullopt;
    return static_cast<size_t>(english - items.begin());
}

inline EnglishPlacement EnglishPlacementFromSettings(std::string_view ai_candidate_position, int candidate_page_size,
                                                     int first_page_count)
{
    EnglishPlacement placement;
    placement.ai_position = AiAssistant::ParseCandidatePosition(ai_candidate_position);
    placement.page_size = static_cast<size_t>((std::max)(candidate_page_size - 1, 1)) + 1;
    placement.first_page_count = static_cast<size_t>(first_page_count);
    return placement;
}

inline bool HasAiSuggestion(const std::vector<WordItem> &items)
{
    return std::any_of(items.begin(), items.end(),
                       [](const WordItem &item) { return item.source == CandidateSource::AiSuggestion; });
}

struct EnglishSlotLearning
{
    size_t english_index = 0;
    std::optional<size_t> selected_index;
    size_t max_slot = 0;
};

inline std::optional<EnglishSlotLearning> EnglishSlotLearningFor(const WordItem &selected, size_t absolute_index,
                                                                 const std::vector<WordItem> &items,
                                                                 size_t slot_maximum)
{
    const auto english_index = SlottedEnglishIndex(items);
    if (!english_index || absolute_index >= items.size() || selected.original_input)
        return std::nullopt;
    const size_t offset = BehindOriginalRowOffset(items);
    const size_t maximum_behind = slot_maximum > offset ? slot_maximum - offset : 0;
    if (absolute_index == *english_index)
        return EnglishSlotLearning{*english_index - offset, std::nullopt, maximum_behind};
    // emoji、颜文字、符号按自己的位置排（最匹配的 emoji 就在首页末位），选它们不是嫌英文排得太前，不让英文后退。
    if (absolute_index > *english_index && selected.source != CandidateSource::EnglishDictionary &&
        selected.source != CandidateSource::Emoji && selected.source != CandidateSource::Kaomoji &&
        selected.source != CandidateSource::Symbol)
        return EnglishSlotLearning{*english_index - offset, absolute_index - offset, maximum_behind};
    return std::nullopt;
}

// Keep asynchronous mixed-input candidates in stable priority slots regardless
// of the order in which their workers finish. English keeps its legacy slotting
// (promoted ahead of AI unless a cloud result forces it behind cloud+AI), and
// emoji/kaomoji are placed at the end of the candidate list so they do not
// displace normal Chinese candidates:
//   second, no cloud: Chinese..., English, AI, ..., emoji, kaomoji, symbols
//   second, cloud:    Chinese..., cloud, AI, English, ..., emoji, kaomoji, symbols
//   page_end:         Chinese..., AI (首页最后一个普通位), 英文补全, emoji (首页末位), ..., kaomoji, symbols
//   cloud only:       Chinese..., cloud, English, ..., emoji, kaomoji, symbols
//   base:             Chinese..., English, ..., emoji, kaomoji, symbols
// 知道每页候选数（page_size）时，最匹配的那个 emoji 单独放在首页末位，其余 emoji 仍在末尾；
// 补全词的默认位置和学到的英文槽位相应让到首页倒数第二位，两者都留在首页。
// 日期时间只在 rq / sj / xq 这类唤醒词上出现，用户打它就是要日期，所以它排在所有异步候选前面，
// 紧跟首个中文候选，展开全部格式的入口紧跟在它后面：Chinese, date/time, 📅日期, cloud, ...
// 字母词（WordItem::latin_word）与首个混输符号最后放：字母词按传进来的先后在前，首个符号在后，只占普通候选的
// 位置，规则见 PlaceInOrdinarySlots；其余符号排在列表最后（颜文字、其余日期格式之后）。别的候选的位置与列表里
// 没有字母词与符号时相同。
// The learned English slot (EnglishPlacement) moves the English candidate away
// from that default afterwards, and explicit English ranking choices are
// reapplied last.
inline void NormalizeMixedCandidateOrder(std::vector<WordItem> &items, size_t local_prefix_slots = 1,
                                         const EnglishPlacement &given_placement = {})
{
    std::optional<WordItem> original = TakeOutOriginalInputCandidate(items);
    EnglishPlacement english_placement = given_placement;
    english_placement.page_size = OrdinaryPageSizeBehindOriginalInput(given_placement.page_size, original.has_value());
    // 精确英文命中且有简拼/不完整输入时先去掉整句猜测：英文、普通词的位置都不动，只少了猜出来的那几条。
    // 完整拼音输入的整句是正常候选，隐藏由调用方按 is_all_complete_pure_pinyin 决定。
    // 英文到达前 input 为空，这里不动列表；英文回来后再归一化时生效，重复归一化不会多删。
    if (english_placement.hide_guessed_sentences && HasExactEnglishCandidate(items, english_placement))
        HideGuessedSentences(items);

    // 字母词与首个符号先取出，固定位置的候选留在原下标，等于在不含它们的列表上放固定位置；列表已归一化过时，
    // 这还原出上次放它们之前的列表，再归一化结果不变。
    bool first_symbol_taken = false;
    std::vector<WordItem> last_placed_group = TakeOutKeepingFixedInPlace(items, [&](const WordItem &item) {
        if (item.latin_word)
            return true;
        if (item.source != CandidateSource::Symbol || first_symbol_taken)
            return false;
        first_symbol_taken = true;
        return true;
    });
    std::stable_partition(last_placed_group.begin(), last_placed_group.end(),
                          [](const WordItem &item) { return item.latin_word; });
    std::vector<WordItem> local_candidates;
    std::vector<WordItem> english_candidates;
    std::vector<WordItem> fixed_english_candidates;
    std::vector<WordItem> emoji_candidates;
    std::vector<WordItem> kaomoji_candidates;
    std::vector<WordItem> symbol_candidates;
    std::vector<WordItem> date_time_candidates;
    std::optional<WordItem> date_time_menu;
    std::optional<WordItem> cloud_candidate;
    std::optional<WordItem> ai_candidate;
    // 最后放回取出的字母词与首个符号时不必再扩容。
    local_candidates.reserve(items.size() + last_placed_group.size());

    for (auto &item : items)
    {
        switch (item.source)
        {
        case CandidateSource::CloudSuggestion:
            if (!cloud_candidate)
                cloud_candidate = std::move(item);
            break;
        case CandidateSource::AiSuggestion:
            if (!ai_candidate)
                ai_candidate = std::move(item);
            break;
        case CandidateSource::EnglishDictionary:
            // 固定了位置的英文不进可移动英文组，不占槽位，最后按固定位置插回；落在首页的固定词
            // 另外计入首页英文数。它若留在组里，第二次归一化时会挤掉上次显示的另一条补全词，
            // 异步结果回来时首页就会反复跳动。
            if (item.fixed_position > 0)
                fixed_english_candidates.push_back(std::move(item));
            else
                english_candidates.push_back(std::move(item));
            break;
        case CandidateSource::Emoji:
            emoji_candidates.push_back(std::move(item));
            break;
        case CandidateSource::Kaomoji:
            kaomoji_candidates.push_back(std::move(item));
            break;
        case CandidateSource::Symbol:
            symbol_candidates.push_back(std::move(item));
            break;
        case CandidateSource::DateTime:
            if (!metasequoia::local_modes::is_date_time_menu_item(item))
                date_time_candidates.push_back(std::move(item));
            else if (!date_time_menu)
                date_time_menu = std::move(item);
            break;
        default:
            // 快捷短语也在这里算本地候选；字母词与符号能占谁的位置另按 IsOrdinaryCandidateSource 判，那里
            // 快捷短语不算普通候选。
            local_candidates.push_back(std::move(item));
            break;
        }
    }

    const bool ai_at_page_end =
        ai_candidate && english_placement.ai_position == AiAssistant::CandidatePosition::PageEnd;
    items = std::move(local_candidates);
    // 同一底词的繁体写法（variant_rank > 0 的项跟在第一写法后面）是一组，任何插入都不落在组中间：
    // 落点在组里时挪到这一组之后。
    const auto outside_spelling_group = [&](size_t index) {
        index = (std::min)(index, items.size());
        while (index < items.size() && items[index].variant_rank > 0)
            ++index;
        return index;
    };
    auto insert_at = [&](size_t index, WordItem candidate) {
        const auto offset = static_cast<std::ptrdiff_t>(outside_spelling_group(index));
        items.insert(items.begin() + offset, std::move(candidate));
    };

    // 能读成拼音的输入优先让精确匹配占槽位：把它挪到英文组最前；没有精确匹配时占槽位的是补全词。
    const bool english_takes_slot = !english_candidates.empty();
    bool completion_takes_slot = false;
    if (english_takes_slot && english_placement.require_exact)
    {
        const auto exact =
            std::find_if(english_candidates.begin(), english_candidates.end(),
                         [&](const WordItem &item) { return IsExactEnglishMatch(item, english_placement); });
        completion_takes_slot = exact == english_candidates.end();
        if (!completion_takes_slot)
            std::rotate(english_candidates.begin(), exact, exact + 1);
    }

    // second 下没有云候选时 AI 紧跟在英文后面，它和英文前面的候选一样不该被额外的英文挤出首页；page_end 的 AI
    // 留到最后再放。
    const bool ai_follows_english = !cloud_candidate && ai_candidate && !ai_at_page_end;
    size_t slot = IndexAfterLocalCandidates(items, local_prefix_slots);
    if (!date_time_candidates.empty())
    {
        insert_at(slot++, std::move(date_time_candidates.front()));
        date_time_candidates.erase(date_time_candidates.begin());
        if (date_time_menu)
            insert_at(slot++, std::move(*date_time_menu));
    }
    if (cloud_candidate)
    {
        insert_at(slot++, std::move(*cloud_candidate));
        if (ai_candidate && !ai_at_page_end)
            insert_at(slot++, std::move(*ai_candidate));
    }
    std::optional<size_t> english_index;
    if (english_takes_slot)
    {
        english_index = outside_spelling_group(slot);
        insert_at(slot++, std::move(english_candidates.front()));
        english_candidates.erase(english_candidates.begin());
    }
    if (ai_follows_english)
        insert_at(slot++, std::move(*ai_candidate));

    // 首个 emoji 是查询里最匹配的，占首页末位；每页不足两个时没有可让的位置，和其余 emoji 一起排末尾。
    std::optional<WordItem> first_page_emoji;
    if (english_placement.page_size >= 2 && !emoji_candidates.empty())
    {
        first_page_emoji = std::move(emoji_candidates.front());
        emoji_candidates.erase(emoji_candidates.begin());
    }
    // 落在首页的固定英文占首页英文数，也占首页的位置；排在首页 emoji 前面的那些插回时会把 emoji 往后挤。
    const size_t page_size = english_placement.page_size;
    const auto fixed_within = [&](size_t positions) {
        return static_cast<size_t>(
            std::count_if(fixed_english_candidates.begin(), fixed_english_candidates.end(),
                          [&](const WordItem &item) { return static_cast<size_t>(item.fixed_position) <= positions; }));
    };
    const size_t fixed_on_first_page = fixed_within(page_size);
    const size_t fixed_before_emoji = first_page_emoji ? fixed_within(page_size - 1) : 0;
    const size_t reserved = (first_page_emoji ? 1 : 0) + fixed_on_first_page;

    // 额外英文也从已经排好序的真实词库结果取，不生成词形。默认位置在英文前面的候选（中文首选、日期、
    // 云、AI）、首页 emoji 和首页上的固定英文都留在首页；每页太小时回到单个英文的原有行为。
    // 占槽位的英文总保留一个，与固定英文无关，未知页大小也沿用原行为。
    const size_t page_end = page_size > reserved ? page_size - reserved : 0;
    const size_t protected_prefix = english_index ? *english_index + (ai_follows_english ? 1 : 0) : 1;
    const size_t english_capacity = page_end > protected_prefix ? page_end - protected_prefix : 1;
    const size_t english_budget = (std::max)(english_placement.first_page_count, size_t{1});
    const size_t movable_budget = english_budget > fixed_on_first_page ? english_budget - fixed_on_first_page : 1;
    const size_t requested_count = page_size > 0 ? (std::min)(movable_budget, english_capacity) : 1;
    std::vector<WordItem> first_page_english;
    if (english_index && requested_count > 1)
    {
        std::vector<std::string> selected_keys{items[*english_index].pinyin};
        for (auto candidate = english_candidates.begin();
             candidate != english_candidates.end() && selected_keys.size() < requested_count;)
        {
            if (std::find(selected_keys.begin(), selected_keys.end(), candidate->pinyin) != selected_keys.end())
            {
                ++candidate;
                continue;
            }
            selected_keys.push_back(candidate->pinyin);
            first_page_english.push_back(std::move(*candidate));
            candidate = english_candidates.erase(candidate);
        }
    }
    const size_t english_group_size = first_page_english.size() + 1;
    const size_t english_slot_maximum = page_size > 0
                                            ? (page_end > english_group_size ? page_end - english_group_size : 0)
                                            : (std::numeric_limits<size_t>::max)();

    for (auto &candidate : english_candidates)
        items.push_back(std::move(candidate));
    for (auto &candidate : emoji_candidates)
        items.push_back(std::move(candidate));
    for (auto &candidate : kaomoji_candidates)
        items.push_back(std::move(candidate));
    for (auto &candidate : date_time_candidates)
        items.push_back(std::move(candidate));

    // 把英文从默认位置挪到学到的槽位；没学过的补全词挪到首页末位（首页末位给了 emoji 时是倒数第二位）。
    // 槽位 0 排在最前，但仍在首位的快捷短语组后面。后面插入的 AI 候选与末尾追加的 emoji/颜文字都在
    // english_index 之后，下标仍然有效。
    std::optional<size_t> target = english_placement.slot;
    if (!target && completion_takes_slot)
        target = english_placement.page_size > 0 ? english_slot_maximum : items.size();
    if (english_index && target)
    {
        target = (std::min)(*target, english_slot_maximum);
        WordItem candidate = std::move(items[*english_index]);
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(*english_index));
        english_index = outside_spelling_group(*target == 0 ? IndexAfterLocalCandidates(items, 0) : *target);
        insert_at(*english_index, std::move(candidate));
    }

    // 首个英文仍服从原有精确匹配/按输入调频，选中的其余英文紧随其后；所有手工固定位置
    // 在最后重新应用，仍有最高优先级。重复归一化和候选扩展不会改变英文组内部的顺序。
    if (english_index)
    {
        size_t next = *english_index + 1;
        for (auto &candidate : first_page_english)
            insert_at(next++, std::move(candidate));
    }

    // 英文挪完再放 emoji，英文的下标不会被它挤动；列表不满一页时它就落在末尾。用户固定了位置的英文
    // 在下面最后插入：排在它前面的那些插回后 emoji 正好回到首页末位，同位时 emoji 让位。
    if (first_page_emoji)
        insert_at(page_size - 1 - fixed_before_emoji, std::move(*first_page_emoji));

    std::stable_sort(
        fixed_english_candidates.begin(), fixed_english_candidates.end(),
        [](const WordItem &left, const WordItem &right) { return left.fixed_position < right.fixed_position; });
    for (auto &candidate : fixed_english_candidates)
        insert_at(static_cast<size_t>(candidate.fixed_position - 1), std::move(candidate));

    PlaceInOrdinarySlots(items, std::move(last_placed_group), page_size);
    if (ai_at_page_end)
    {
        PlaceAtFirstPageEnd(items, std::move(*ai_candidate), page_size, [&](const WordItem &item) {
            return item.source == CandidateSource::CloudSuggestion || item.source == CandidateSource::DateTime ||
                   IsExactEnglishMatch(item, english_placement);
        });
    }
    // 其余符号在首个符号之后追加：首个符号没有普通位置可占、排到末尾时，再归一化取到的首个符号还是它。
    for (auto &candidate : symbol_candidates)
        items.push_back(std::move(candidate));
    if (original)
        items.insert(items.begin(), std::move(*original));
}

inline std::vector<WordItem> ArrangeWithAiPlacement(std::vector<WordItem> items, const EnglishPlacement &placement)
{
    if (HasAiSuggestion(items))
        NormalizeMixedCandidateOrder(items, 1, placement);
    return items;
}

template <typename Expand>
std::vector<WordItem> ExpandedWithAiPlacement(std::vector<WordItem> items, const EnglishPlacement &placement,
                                              Expand &&expand)
{
    items = expand(std::move(items));
    if (placement.ai_position == AiAssistant::CandidatePosition::PageEnd && HasAiSuggestion(items))
        NormalizeMixedCandidateOrder(items, 1, placement);
    return items;
}
} // namespace FanyImeIpc

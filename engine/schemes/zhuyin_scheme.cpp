#include "zhuyin_scheme.h"

#include "../providers/zhuyin_candidate_provider.h"

#include <algorithm>
#include <utility>

namespace metasequoia::zhuyin
{
bool PendingSyllable::insert_key(char dachen_key) noexcept
{
    const auto *info = FanyImeZhuyin::LookupSymbol(dachen_key);
    if (!info)
        return false;
    switch (info->kind)
    {
    case FanyImeZhuyin::SlotKind::Initial:
        initial_key = info->key;
        break;
    case FanyImeZhuyin::SlotKind::Medial:
        medial_key = info->key;
        break;
    case FanyImeZhuyin::SlotKind::Rime:
        rime_key = info->key;
        break;
    }
    return true;
}

bool PendingSyllable::pop() noexcept
{
    if (rime_key.has_value())
    {
        rime_key.reset();
        return true;
    }
    if (medial_key.has_value())
    {
        medial_key.reset();
        return true;
    }
    if (initial_key.has_value())
    {
        initial_key.reset();
        return true;
    }
    return false;
}

std::string PendingSyllable::bopomofo() const
{
    std::string out;
    out.reserve(9);
    for (const auto &slot : {initial_key, medial_key, rime_key})
    {
        if (slot.has_value())
        {
            if (const auto *info = FanyImeZhuyin::LookupSymbol(*slot))
                out.append(info->symbol_utf8);
        }
    }
    return out;
}

std::string PendingSyllable::keys() const
{
    std::string out;
    out.reserve(3);
    for (const auto &slot : {initial_key, medial_key, rime_key})
    {
        if (slot.has_value())
            out.push_back(*slot);
    }
    return out;
}

std::optional<std::string> PendingSyllable::toned(const char *tone_mark) const
{
    if (empty())
        return std::nullopt;
    std::string out = bopomofo();
    if (tone_mark && *tone_mark != '\0')
        out.append(tone_mark);
    return out;
}
} // namespace metasequoia::zhuyin

ZhuyinScheme::ZhuyinScheme(ZhuyinCandidateProvider *provider) : provider_(provider)
{
}

void ZhuyinScheme::reset()
{
    clear_composition();
    committed_.clear();
}

void ZhuyinScheme::clear_composition() noexcept
{
    syllables_.clear();
    pins_.clear();
    pending_.clear();
    conversion_.clear();
    close_list();
    key_strokes_.clear();
}

bool ZhuyinScheme::is_composing() const noexcept
{
    return !syllables_.empty() || !pending_.empty();
}

std::string_view ZhuyinScheme::spelling_symbols() const noexcept
{
    return FanyImeZhuyin::SpellingSymbols(is_composing(), list_open_);
}

bool ZhuyinScheme::is_valid_syllable(std::string_view toned) const
{
    if (toned.empty())
        return false;
    if (provider_ && provider_->ready())
        return provider_->has_syllable(toned);
    // Offline fallback when no `msime-zhuyin.db` is mounted: any non-empty slot-ordered pending syllable is accepted.
    return true;
}

void ZhuyinScheme::reconvert()
{
    conversion_.clear();
    if (syllables_.empty())
        return;

    std::vector<std::string> readings;
    readings.reserve(syllables_.size());
    for (const auto &s : syllables_)
        readings.push_back(s.reading);

    if (provider_ && provider_->ready())
    {
        conversion_ = provider_->convert(readings, pins_);
    }
    else
    {
        // Fallback path without dictionary: honor pins and keep raw readings for unpinned syllables.
        conversion_ = metasequoia::zhuyin::convert(
            readings.size(), pins_,
            [](std::size_t, std::size_t) -> std::optional<std::pair<std::string, metasequoia::zhuyin::ZhuyinEntry>> {
                return std::nullopt;
            },
            [&readings](std::size_t index) { return readings[index]; });
    }
}

void ZhuyinScheme::shift_leftmost_word()
{
    if (conversion_.empty())
        return;
    const auto &first = conversion_.front();
    const std::size_t end = first.end;
    committed_.append(first.text);
    if (end <= syllables_.size())
        syllables_.erase(syllables_.begin(), syllables_.begin() + static_cast<std::ptrdiff_t>(end));
    else
        syllables_.clear();

    pins_.erase(std::remove_if(pins_.begin(), pins_.end(),
                               [end](const metasequoia::zhuyin::Span &pin) { return pin.start < end; }),
                pins_.end());
    for (auto &pin : pins_)
    {
        pin.start -= end;
        pin.end -= end;
    }
}

bool ZhuyinScheme::open_list()
{
    list_.clear();
    list_open_ = false;
    if (syllables_.empty() || !provider_ || !provider_->ready())
        return false;

    std::vector<std::string> readings;
    readings.reserve(syllables_.size());
    for (const auto &s : syllables_)
        readings.push_back(s.reading);

    const std::size_t count = readings.size();
    for (std::size_t start = 0; start < count; ++start)
    {
        const auto sub =
            std::vector<std::string>(readings.begin() + static_cast<std::ptrdiff_t>(start), readings.end());
        const std::string key = metasequoia::zhuyin::join_syllables(sub, 0, sub.size());
        // Query exact entries for this suffix span `start..count`.
        const auto suffix_items = provider_->query_suffix_candidates(sub, 256);
        for (const auto &item : suffix_items)
        {
            if (item.pinyin == key)
            {
                list_.push_back(metasequoia::zhuyin::ListCandidate{item.word, start, key});
            }
        }
    }
    list_open_ = !list_.empty();
    return list_open_;
}

void ZhuyinScheme::close_list() noexcept
{
    list_open_ = false;
    list_.clear();
}

bool ZhuyinScheme::select_candidate(std::size_t index)
{
    if (!list_open_ || index >= list_.size())
        return false;
    metasequoia::zhuyin::ListCandidate chosen = std::move(list_[index]);
    metasequoia::zhuyin::Span pin{chosen.start, syllables_.size(), std::move(chosen.key), std::move(chosen.text)};

    pins_.erase(
        std::remove_if(pins_.begin(), pins_.end(),
                       [&pin](const metasequoia::zhuyin::Span &other) { return other.overlaps(pin.start, pin.end); }),
        pins_.end());
    pins_.push_back(std::move(pin));
    std::sort(pins_.begin(), pins_.end(),
              [](const metasequoia::zhuyin::Span &a, const metasequoia::zhuyin::Span &b) { return a.start < b.start; });
    close_list();
    reconvert();
    return true;
}

bool ZhuyinScheme::handle_char(char ascii_key)
{
    if (const char *mark = FanyImeZhuyin::LookupShiftPunctuation(ascii_key))
    {
        std::string text = take_text();
        committed_.append(text);
        committed_.append(mark);
        return true;
    }

    if (list_open_)
    {
        const auto ch = static_cast<uint32_t>(static_cast<unsigned char>(ascii_key));
        if (!FanyImeZhuyin::IsAsciiLower(ch) && !FanyImeZhuyin::IsListOpenSymbol(ch))
            return false;
        close_list();
    }

    if (pending_.insert_key(ascii_key))
        return true;

    const char *tone_mark = FanyImeZhuyin::LookupToneMark(ascii_key);
    if (!tone_mark)
        return false;

    if (!is_composing())
        return false;

    const auto toned = pending_.toned(tone_mark);
    if (!toned.has_value())
    {
        // Tone key with no pending syllable: Space opens the candidate list, tone digits are swallowed.
        if (ascii_key == ' ')
            open_list();
        return true;
    }

    if (!is_valid_syllable(*toned))
    {
        // Invalid syllable stays pending (libchewing behavior).
        return true;
    }

    if (syllables_.size() >= metasequoia::zhuyin::kMaxSyllables)
        shift_leftmost_word();

    std::string keys = pending_.keys();
    keys.push_back(ascii_key);
    syllables_.push_back(metasequoia::zhuyin::CompletedSyllable{std::move(keys), *toned});
    pending_.clear();
    reconvert();
    return true;
}

void ZhuyinScheme::handle_key(ImeKeyCode vk, ImeModifierMask modifiers_down, ImeCharacter wch)
{
    if (vk == ImeKey::Escape)
    {
        if (list_open_)
            close_list();
        else
            clear_composition();
        return;
    }

    if (vk == ImeKey::Return)
    {
        if (is_composing())
        {
            std::string text = take_text();
            committed_.append(text);
        }
        return;
    }

    if (vk == ImeKey::Backspace)
    {
        if (!is_composing())
            return;
        if (list_open_)
        {
            close_list();
            return;
        }
        if (pending_.pop())
            return;
        if (!syllables_.empty())
        {
            const std::size_t end = syllables_.size();
            syllables_.pop_back();
            pins_.erase(std::remove_if(pins_.begin(), pins_.end(),
                                       [end](const metasequoia::zhuyin::Span &pin) { return pin.end == end; }),
                        pins_.end());
            reconvert();
            if (!is_composing())
                clear_composition();
        }
        return;
    }

    if (vk == ImeKey::Down)
    {
        if (!is_composing())
            return;
        if (list_open_)
            close_list();
        else
            open_list();
        return;
    }

    // Ignore numpad keys for phonetic input.
    if (FanyImeZhuyin::IsNumpadKey(static_cast<uint32_t>(vk)))
        return;

    char ch = '\0';
    if (wch > 0 && wch <= 0x7F)
    {
        ch = static_cast<char>(wch);
    }
    else if (vk == ImeKey::Space)
    {
        ch = ' ';
    }
    else if (vk >= 'A' && vk <= 'Z')
    {
        const bool shift = (modifiers_down & FanyImeZhuyin::kModShift) != 0;
        ch = shift ? static_cast<char>(vk) : static_cast<char>(vk + ('a' - 'A'));
    }
    else if (vk >= '0' && vk <= '9')
    {
        ch = static_cast<char>(vk);
    }
    else
    {
        return;
    }

    if (handle_char(ch))
    {
        key_strokes_.push_back(KeyStroke{vk, modifiers_down, wch});
    }
}

void ZhuyinScheme::set_raw_input(const std::string &raw_input, const std::string &raw_input_with_cases)
{
    clear_composition();
    committed_.clear();
    const std::string &source = raw_input_with_cases.empty() ? raw_input : raw_input_with_cases;
    for (const char ch : source)
    {
        handle_char(ch);
    }
}

std::string ZhuyinScheme::converted_text() const
{
    return metasequoia::zhuyin::join_spans_text(conversion_);
}

std::string ZhuyinScheme::reading() const
{
    std::string out = converted_text();
    out.append(pending_.bopomofo());
    return out;
}

std::string ZhuyinScheme::editing_text() const
{
    std::string out;
    for (const auto &s : syllables_)
        out.append(s.keys);
    out.append(pending_.keys());
    return out;
}

std::string ZhuyinScheme::joined_syllables() const
{
    std::string out;
    for (std::size_t i = 0; i < syllables_.size(); ++i)
    {
        if (i > 0)
            out.push_back(' ');
        out.append(syllables_[i].reading);
    }
    return out;
}

std::string ZhuyinScheme::take_text()
{
    std::string text = converted_text();
    clear_composition();
    return text;
}

std::string ZhuyinScheme::take_committed()
{
    std::string out;
    out.swap(committed_);
    return out;
}

QueryRequest ZhuyinScheme::build_request() const
{
    QueryRequest request;
    request.scheme = SchemeType::Zhuyin;
    request.raw_input = editing_text();
    request.raw_input_with_cases = request.raw_input;
    request.normalized_input = joined_syllables();
    request.raw_segmentation = request.raw_input;
    request.normalized_segmentation = reading();
    request.segmentation = request.normalized_segmentation;
    request.key_strokes = key_strokes_;
    request.valid = is_composing();
    return request;
}

std::string ZhuyinScheme::get_preedit() const
{
    return reading();
}

SchemeType ZhuyinScheme::type() const
{
    return SchemeType::Zhuyin;
}

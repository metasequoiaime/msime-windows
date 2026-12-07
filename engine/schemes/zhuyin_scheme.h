#pragma once

#include "input_scheme.h"
#include "../contracts/zhuyin_key_policy.h"
#include "../zhuyin/zhuyin_conversion.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ZhuyinCandidateProvider;

namespace metasequoia::zhuyin
{
// Untoned syllable under construction: at most one symbol per slot (Initial, Medial, Rime).
// A key of a kind already present replaces that slot (order-independent input); Backspace
// removes slots in fixed syllable order (Rime -> Medial -> Initial).
struct PendingSyllable
{
    std::optional<char> initial_key;
    std::optional<char> medial_key;
    std::optional<char> rime_key;

    bool empty() const noexcept
    {
        return !initial_key.has_value() && !medial_key.has_value() && !rime_key.has_value();
    }

    // Inserts a Dachen ASCII key into its slot, replacing any existing symbol in that slot.
    bool insert_key(char dachen_key) noexcept;

    // Removes the last filled slot in syllable order (Rime -> Medial -> Initial).
    bool pop() noexcept;

    void clear() noexcept
    {
        initial_key.reset();
        medial_key.reset();
        rime_key.reset();
    }

    // UTF-8 Bopomofo symbols in syllable order (e.g. "ㄋㄧ").
    std::string bopomofo() const;

    // Canonical Dachen ASCII keys in syllable order (e.g. "su" for "ㄋㄧ").
    std::string keys() const;

    // Space-free toned syllable for `msime-zhuyin.db` lookup (e.g. "ㄋㄧˇ"), or std::nullopt when empty.
    std::optional<std::string> toned(const char *tone_mark) const;
};

struct CompletedSyllable
{
    // Canonical Dachen keys + tone key (e.g. "su3" for ㄋㄧˇ).
    std::string keys;
    // Toned UTF-8 Bopomofo reading (e.g. "ㄋㄧˇ", unmarked for tone 1).
    std::string reading;
};

struct ListCandidate
{
    std::string text;
    std::size_t start = 0;
    std::string key;
};
} // namespace metasequoia::zhuyin

class ZhuyinScheme : public IInputScheme
{
  public:
    explicit ZhuyinScheme(ZhuyinCandidateProvider *provider = nullptr);

    void reset() override;
    void handle_key(ImeKeyCode vk, ImeModifierMask modifiers_down, ImeCharacter wch) override;
    void set_raw_input(const std::string &raw_input, const std::string &raw_input_with_cases) override;
    QueryRequest build_request() const override;
    std::string get_preedit() const override;
    SchemeType type() const override;

    // Returns whether the last key was claimed by the Zhuyin state machine.
    bool handle_char(char ascii_key);
    bool open_list();
    void close_list() noexcept;
    bool select_candidate(std::size_t index);

    bool is_composing() const noexcept;
    bool list_open() const noexcept
    {
        return list_open_;
    }
    const std::vector<metasequoia::zhuyin::ListCandidate> &candidates() const noexcept
    {
        return list_;
    }
    const std::vector<metasequoia::zhuyin::Span> &conversion() const noexcept
    {
        return conversion_;
    }
    const metasequoia::zhuyin::PendingSyllable &pending() const noexcept
    {
        return pending_;
    }

    // Current converted text without clearing composition.
    std::string converted_text() const;
    // Converted text + pending bopomofo symbols (e.g. "你好ㄇㄚ").
    std::string reading() const;
    // Typed Dachen ASCII keys for all completed syllables + pending syllable.
    std::string editing_text() const;
    // Space-separated toned Zhuyin syllables (e.g. "ㄋㄧˇ ㄏㄠˇ").
    std::string joined_syllables() const;

    // Finalizes converted text (dropping any pending syllable) and clears composition.
    std::string take_text();
    // Drains text committed by Enter, Shift punctuation, or MAX_SYLLABLES auto-shift.
    std::string take_committed();

    // Non-letter symbols claimed by the scheme in its current state (IDLE / DACHEN / LIST_OPEN).
    std::string_view spelling_symbols() const noexcept;

  private:
    void clear_composition() noexcept;
    void reconvert();
    void shift_leftmost_word();
    bool is_valid_syllable(std::string_view toned) const;

    ZhuyinCandidateProvider *provider_ = nullptr;
    std::vector<metasequoia::zhuyin::CompletedSyllable> syllables_;
    std::vector<metasequoia::zhuyin::Span> pins_;
    metasequoia::zhuyin::PendingSyllable pending_;
    std::vector<metasequoia::zhuyin::Span> conversion_;
    bool list_open_ = false;
    std::vector<metasequoia::zhuyin::ListCandidate> list_;
    std::string committed_;
    std::vector<KeyStroke> key_strokes_;
};

#pragma once

#include "key_chord.h"
#include "windows_ipc.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define FANY_IME_HOST_SWITCHES(X)                                                                                      \
    X(LanguageBar, language_bar, "bar", "language_bar", "enabled", true, Flag)                                         \
    X(LanguageBarImeMode, language_bar_ime_mode, "bar_mode", "language_bar", "show_ime_mode", true, Flag)              \
    X(LanguageBarDoubleSingleByte, language_bar_double_single_byte, "bar_width", "language_bar",                       \
      "show_double_single_byte", true, Flag)                                                                           \
    X(LanguageBarPunctuation, language_bar_punctuation, "bar_punct", "language_bar", "show_punctuation", true, Flag)   \
    X(SwitchLanguageShift, switch_language_shift, "shift", "keybindings", "switch_language_shift", true, Flag)         \
    X(SwitchLanguageCtrl, switch_language_ctrl, "ctrl", "keybindings", "switch_language_ctrl", false, Flag)            \
    X(SwitchLanguageCtrlAltSpace, switch_language_ctrl_alt_space, "cas", "keybindings",                                \
      "switch_language_ctrl_alt_space", true, Flag)                                                                    \
    X(CharacterSetShortcut, character_set_shortcut, "charset", "keybindings", "toggle_character_set_ctrl_shift_f",     \
      true, Flag)                                                                                                      \
    X(JapaneseShortcut, japanese_shortcut, "jp_key", "keybindings", "toggle_japanese_ctrl_shift_r", false, Flag)       \
    X(CommitPinyinShiftEnter, commit_pinyin_shift_enter, "shift_enter", "keybindings", "commit_pinyin_shift_enter",    \
      true, Flag)                                                                                                      \
    X(DrDictEnabled, dr_dict_enabled, "dr", "dr_dict", "enabled", false, FlagThatSendsTextOut)                         \
    X(DrDictLookupCandidate, dr_dict_lookup_candidate, "dr_lookup", "dr_dict", "lookup_candidate_ctrl_shift_enter",    \
      false, FlagThatSendsTextOut)                                                                                     \
    X(CandidateTranslations, candidate_translations, "gloss", "general", "candidate_translations", false,              \
      FlagThatSendsTextOut)                                                                                            \
    X(EnglishCandidateTranslations, english_candidate_translations, "en_gloss", "general",                             \
      "english_candidate_translations", false, FlagThatSendsTextOut)                                                   \
    X(TabJumpsOutOfPair, tab_jumps_out_of_pair, "tab_pair", "input", "tab_jumps_out_of_pair", false, Flag)             \
    X(NumpadTypesDigits, numpad_types_digits, "numpad", "input", "numpad_types_digits", false, Flag)

namespace FanyImeHostSettings
{
namespace detail
{
enum Position : std::uint32_t
{
    DefaultEnglishPosition,
    JapaneseModePosition,
#define FANY_IME_POSITION(Name, member, wire, section, key, factory, spelling) Name##Position,
    FANY_IME_HOST_SWITCHES(FANY_IME_POSITION)
#undef FANY_IME_POSITION
    AfterSwitches,
};
} // namespace detail

namespace Field
{
inline constexpr std::uint32_t DefaultEnglish = 1u << detail::DefaultEnglishPosition;
inline constexpr std::uint32_t JapaneseMode = 1u << detail::JapaneseModePosition;
#define FANY_IME_FIELD(Name, member, wire, section, key, factory, spelling)                                            \
    inline constexpr std::uint32_t Name = 1u << detail::Name##Position;
FANY_IME_HOST_SWITCHES(FANY_IME_FIELD)
#undef FANY_IME_FIELD
inline constexpr std::uint32_t Switches = (1u << detail::AfterSwitches) - 1 - DefaultEnglish - JapaneseMode;
inline constexpr std::uint32_t PunctuationLock = 1u << detail::AfterSwitches;
inline constexpr std::uint32_t Chord0 = PunctuationLock << 1;
inline constexpr std::uint32_t Chord1 = PunctuationLock << 2;
inline constexpr std::uint32_t Chord2 = PunctuationLock << 3;
inline constexpr std::uint32_t VimModeApps = PunctuationLock << 4;
inline constexpr std::uint32_t All = (VimModeApps << 1) - 1;
} // namespace Field

struct Switches
{
#define FANY_IME_MEMBER(Name, member, wire, section, key, factory, spelling) bool member = factory;
    FANY_IME_HOST_SWITCHES(FANY_IME_MEMBER)
#undef FANY_IME_MEMBER
};

struct SwitchDefinition
{
    std::uint32_t field;
    bool Switches::*member;
    std::string_view wire;
    std::string_view section;
    std::string_view key;
};

inline constexpr SwitchDefinition SwitchDefinitions[] = {
#define FANY_IME_DEFINITION(Name, member, wire, section, key, factory, spelling)                                       \
    {Field::Name, &Switches::member, wire, section, key},
    FANY_IME_HOST_SWITCHES(FANY_IME_DEFINITION)
#undef FANY_IME_DEFINITION
};

struct Settings : Switches
{
    std::uint32_t present = Field::All;
    bool default_english = false;
    int punctuation_lock = 0;
    bool japanese_mode = false;
    std::vector<std::string> vim_mode_apps;
    std::array<FanyImeKeyChord::Binding, 3> input_state_chords{};
};

struct Update
{
    std::uint32_t revision = 0;
    std::optional<Settings> settings;
};

constexpr wchar_t FormatVersion = 1;
constexpr std::size_t PacketChars = FanyImePipeLimits::CandidateTextCapacity;
constexpr std::size_t HeaderChars = 5;
constexpr std::size_t MaxChunkChars = PacketChars - HeaderChars - 1;
constexpr std::size_t MaxFrames = 16;

namespace detail
{
struct Flag
{
    std::string_view name;
    std::uint32_t field;
    bool Settings::*member;
};

inline constexpr Flag Flags[] = {{"english", Field::DefaultEnglish, &Settings::default_english},
                                 {"japanese", Field::JapaneseMode, &Settings::japanese_mode},
#define FANY_IME_FLAG(Name, member, wire, section, key, factory, spelling) {wire, Field::Name, &Settings::member},
                                 FANY_IME_HOST_SWITCHES(FANY_IME_FLAG)
#undef FANY_IME_FLAG
};

constexpr bool FlagsFollowTheirFieldBits()
{
    for (std::size_t i = 0; i < std::size(Flags); ++i)
        if (Flags[i].field != (1u << i))
            return false;
    return true;
}

static_assert(FlagsFollowTheirFieldBits(), "a flag's place in Flags is its bit in Settings::present");
inline constexpr std::string_view LockKey = "lock";
inline constexpr std::string_view VimKey = "vim";
inline constexpr std::string_view VimListKey = "vim_list";
inline constexpr std::string_view ChordKeys[] = {"chord0", "chord1", "chord2"};

inline bool ParseNumber(std::string_view text, unsigned limit, unsigned &value)
{
    if (text.empty() || text.size() > 4)
        return false;
    value = 0;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
            return false;
        value = value * 10 + static_cast<unsigned>(ch - '0');
    }
    return value <= limit;
}

inline std::string Body(const Settings &settings)
{
    std::string body;
    const auto line = [&](std::string_view key, std::string_view value) {
        body.append(key).append(1, ' ').append(value).append(1, '\n');
    };
    const auto carries = [&](std::uint32_t field) { return (settings.present & field) != 0; };
    for (std::size_t i = 0; i < std::size(Flags); ++i)
        if (carries(1u << i))
            line(Flags[i].name, settings.*Flags[i].member ? "1" : "0");
    if (carries(Field::PunctuationLock))
        line(LockKey, std::to_string(settings.punctuation_lock));
    for (std::size_t i = 0; i < settings.input_state_chords.size(); ++i)
        if (carries(Field::Chord0 << i))
            line(ChordKeys[i], std::to_string(settings.input_state_chords[i].modifiers) + ":" +
                                   std::to_string(settings.input_state_chords[i].key));
    if (carries(Field::VimModeApps))
    {
        line(VimListKey, "1");
        for (const std::string &app : settings.vim_mode_apps)
            if (app.find_first_of(std::string_view("\n\0", 2)) == std::string::npos)
                line(VimKey, app);
    }
    return body;
}

inline std::optional<Settings> ParseBody(std::string_view body)
{
    Settings settings;
    settings.present = 0;
    while (!body.empty())
    {
        const std::size_t end = body.find('\n');
        if (end == std::string_view::npos)
            return std::nullopt;
        const std::string_view text = body.substr(0, end);
        body.remove_prefix(end + 1);
        const std::size_t space = text.find(' ');
        if (space == std::string_view::npos)
            return std::nullopt;
        const std::string_view key = text.substr(0, space);
        const std::string_view value = text.substr(space + 1);
        unsigned number = 0;
        for (std::size_t i = 0; i < std::size(Flags); ++i)
            if (key == Flags[i].name)
            {
                if (!ParseNumber(value, 1, number))
                    return std::nullopt;
                settings.*Flags[i].member = number != 0;
                settings.present |= 1u << i;
            }
        if (key == LockKey)
        {
            if (!ParseNumber(value, 2, number))
                return std::nullopt;
            settings.punctuation_lock = static_cast<int>(number);
            settings.present |= Field::PunctuationLock;
        }
        for (std::size_t i = 0; i < std::size(ChordKeys); ++i)
            if (key == ChordKeys[i])
            {
                const std::size_t colon = value.find(':');
                FanyImeKeyChord::Binding binding;
                if (colon == std::string_view::npos || !ParseNumber(value.substr(0, colon), 15, binding.modifiers) ||
                    !ParseNumber(value.substr(colon + 1), 255, binding.key))
                    return std::nullopt;
                settings.input_state_chords[i] = binding;
                settings.present |= Field::Chord0 << i;
            }
        if (key == VimListKey)
            settings.present |= Field::VimModeApps;
        if (key == VimKey)
            settings.vim_mode_apps.emplace_back(value);
    }
    return settings;
}
} // namespace detail

inline bool operator==(const Settings &left, const Settings &right)
{
    return detail::Body(left) == detail::Body(right);
}

inline std::vector<std::wstring> Encode(const Settings &settings, std::uint32_t revision)
{
    std::string body = detail::Body(settings);
    if (body.size() > MaxFrames * MaxChunkChars)
        body.clear();
    const std::size_t count = body.empty() ? 1 : (body.size() + MaxChunkChars - 1) / MaxChunkChars;
    std::vector<std::wstring> frames;
    for (std::size_t index = 0; index < count; ++index)
    {
        std::wstring frame{FormatVersion, static_cast<wchar_t>(index + 1), static_cast<wchar_t>(count),
                           static_cast<wchar_t>(0x8000u | (revision & 0x7FFFu)),
                           static_cast<wchar_t>(0x8000u | ((revision >> 15) & 0x7FFFu))};
        const std::size_t offset = index * MaxChunkChars;
        for (std::size_t i = offset; i < body.size() && i < offset + MaxChunkChars; ++i)
            frame.push_back(static_cast<wchar_t>(static_cast<unsigned char>(body[i])));
        frames.push_back(std::move(frame));
    }
    return frames;
}

class Assembler
{
  public:
    std::optional<Update> Accept(const wchar_t (&data)[PacketChars])
    {
        std::size_t end = HeaderChars;
        while (end < PacketChars && data[end] != L'\0')
            ++end;
        const std::size_t index = data[1];
        const std::size_t count = data[2];
        const std::uint32_t revision =
            (static_cast<std::uint32_t>(data[3]) & 0x7FFFu) | ((static_cast<std::uint32_t>(data[4]) & 0x7FFFu) << 15);
        if (data[0] != FormatVersion || end == PacketChars || index == 0 || count > MaxFrames || index > count ||
            revision <= accepted_)
        {
            next_ = 0;
            return std::nullopt;
        }
        if (index == 1)
        {
            body_.clear();
            revision_ = revision;
            count_ = count;
        }
        else if (index != next_ || revision != revision_ || count != count_)
        {
            next_ = 0;
            return std::nullopt;
        }
        for (std::size_t i = HeaderChars; i < end; ++i)
        {
            if (data[i] > 0xFF)
            {
                next_ = 0;
                return std::nullopt;
            }
            body_.push_back(static_cast<char>(data[i]));
        }
        if (index < count)
        {
            next_ = index + 1;
            return std::nullopt;
        }
        next_ = 0;
        Update update{revision, std::nullopt};
        if (!body_.empty())
        {
            update.settings = detail::ParseBody(body_);
            if (!update.settings)
                return std::nullopt;
        }
        accepted_ = revision;
        return update;
    }

  private:
    std::string body_;
    std::uint32_t accepted_ = 0;
    std::uint32_t revision_ = 0;
    std::size_t count_ = 0;
    std::size_t next_ = 0;
};
} // namespace FanyImeHostSettings

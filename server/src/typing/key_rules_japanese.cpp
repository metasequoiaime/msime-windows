#include "typing/key_rules.h"

#include "engine/japanese/romaji_converter.h"
#include "ipc/input_key_policy.h"
#include "utils/common_utils.h"

#include <windows.h>

namespace typing
{
// Match TSF classification, including the negotiated temporary R-mode policy.
bool IsJapaneseInputMode(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return FanyImeTemporaryJapanese::IsMode(request.settings.japanese_input_mode, snapshot.temporary_japanese_policy,
                                            snapshot.display_raw.data(), snapshot.display_raw.size());
}

std::wstring JapaneseScriptText(std::string_view raw, UINT key)
{
    std::wstring text;
    if (key == VK_F9)
    {
        for (const unsigned char ch : raw)
            if (ch != '\'')
                text.push_back(ch >= '!' && ch <= '~' ? static_cast<wchar_t>(0xff01 + ch - '!') : ch);
        return text;
    }
    while (!raw.empty())
    {
        const auto segment = japanese::FirstRomajiSegment(raw);
        if (segment.empty())
            break;
        const auto converted = japanese::ConvertRomaji(segment);
        const auto &kana = converted.hiragana;
        text += string_to_wstring(key == VK_F6 ? kana : japanese::HiraganaToKatakana(kana));
        // Preserve the actual keystrokes of an unfinished syllable.
        const auto consumed = converted.segments.empty() ? 0 : converted.segments.back().input_end;
        const auto pending = segment.substr(consumed);
        text.append(pending.begin(), pending.end());
        raw.remove_prefix(static_cast<size_t>(segment.data() - raw.data()) + segment.size());
    }
    if (key == VK_F8 && !text.empty())
    {
        const int length = static_cast<int>(text.size());
        const int size = LCMapStringW(MAKELCID(MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT), SORT_DEFAULT),
                                      LCMAP_HALFWIDTH, text.data(), length, nullptr, 0);
        std::wstring half(size, L'\0');
        if (size && LCMapStringW(MAKELCID(MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT), SORT_DEFAULT), LCMAP_HALFWIDTH,
                                 text.data(), length, half.data(), size))
            return half;
    }
    return text;
}

bool JapaneseKeyTurnsPage(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return FanyImeTemporaryJapanese::CandidateKeyTurnsPage(
        snapshot.japanese_candidate_key, request.settings.paging_minus_equal, request.key.keycode, request.key.wch,
        snapshot.page_index, request.settings.paging_brackets);
}

// 日语模式下第一页的 '-' 不翻页，而是长音符（ー）的输入键。空编码时也要起头组合，
// 候选框第一项是长音符 ー、第二项是普通连字符 '-'（见日语候选提供者）。
bool IsJapaneseLongVowelKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return !JapaneseKeyTurnsPage(request, snapshot) &&
           FanyImeIpc::ResolveJapaneseKeyRoute(IsJapaneseInputMode(request, snapshot), request.key.keycode,
                                               request.key.wch, request.key.modifiers, snapshot.has_engine)
               .long_vowel;
}

// 未协商的客户端仍按旧规则处理。
bool IsJapaneseDisabledPagingKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return !JapaneseKeyTurnsPage(request, snapshot) &&
           FanyImeIpc::ResolveJapaneseKeyRoute(IsJapaneseInputMode(request, snapshot), request.key.keycode,
                                               request.key.wch, request.key.modifiers, snapshot.has_engine)
               .suppress_paging;
}
} // namespace typing

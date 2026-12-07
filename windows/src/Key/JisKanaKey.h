#pragma once
#include "../../../engine/contracts/jis_kana.h"
#include "../../../engine/contracts/temporary_japanese_input.h"
#include <Windows.h>

inline bool ClassifyJisKana(UINT vk, LPARAM data, UINT mods, bool japaneseMode, FanyImeTemporaryJapanese::Policy policy,
                            const wchar_t *raw, size_t length, WCHAR &ch)
{
    using namespace FanyImeTemporaryJapanese;
    if (!(policy & JisKana) || (policy & EnglishCandidates) || (mods & 6u) ||
        !IsMode(japaneseMode, policy, raw, length))
        return false;
    if (japaneseMode && !length && (policy & Allowed) && vk == 'R' && (mods & 1u))
        return false;
    if (japanese::JisEditKey(vk) || vk == VK_RETURN)
        return !(mods & 7u) && length > (japaneseMode ? 0u : 1u);
    if (vk == VK_PACKET || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || (data & (1L << 24)))
        return false;
    const UINT scan = (static_cast<UINT_PTR>(data) >> 16) & 255;
    const auto kana = japanese::JisKanaKey(scan ? scan : MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX), (mods & 1u) != 0);
    if (!kana)
        return false;
    ch = kana;
    return true;
}

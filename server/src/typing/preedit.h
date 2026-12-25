#pragma once

#include <string>
#include <string_view>
#include "engine/contracts/romaji_preedit.h"
#include "typing/composition_view.h"

namespace typing
{
struct PreeditSettings
{
    japanese::PreeditStyle window_japanese_style = japanese::PreeditStyle::Segmented;
    japanese::PreeditStyle tsf_japanese_style = japanese::PreeditStyle::Segmented;
    bool japanese_edit_by_kana = false;
    bool window_shuangpin_quanpin = false;
    bool tsf_shuangpin_quanpin = false;
    bool tsf_raw_style = false;
};

// 候选窗预编辑，光标处插一个 U+E000。
std::wstring FormatPreedit(const CompositionView &view, const PreeditSettings &settings,
                           japanese::PreeditRange *confirmed = nullptr);
// 回给 TSF 的行内预编辑：word 是造词前缀，raw 是剩余按键原串。双拼开启「显示全拼」时是转换后的
// 全拼，末尾附光标映射表（engine/contracts/preedit_caret_map.h）。
std::wstring FormatTsfPreedit(const CompositionView &view, const PreeditSettings &settings, const std::wstring &word,
                              const std::string &raw);
bool CarriesPreedit(std::string_view tsf_style, bool temporary_japanese_mode, bool quanpin_session);
} // namespace typing

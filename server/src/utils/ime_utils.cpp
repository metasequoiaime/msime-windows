#include "ime_utils.h"
#include "config/ime_config.h"
#include "global/globals.h"

typing::PreeditSettings ConfiguredPreeditSettings()
{
    typing::PreeditSettings settings;
    settings.window_japanese_style = GetConfiguredJapanesePreeditStyle(true);
    settings.tsf_japanese_style = GetConfiguredJapanesePreeditStyle(false);
    settings.japanese_edit_by_kana = GetConfiguredJapaneseEditByKana();
    settings.window_shuangpin_quanpin = GetConfiguredCandidateWindowPreeditShuangpinQuanpin();
    settings.tsf_shuangpin_quanpin = GetConfiguredTsfPreeditShuangpinQuanpin();
    settings.tsf_raw_style = GetConfiguredTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Raw;
    return settings;
}

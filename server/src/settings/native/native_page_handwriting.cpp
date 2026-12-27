#include "settings/native/native_page_skin_common.h"

// partials/handwriting-settings.html + modules/handwriting-settings.ts + handwriting-settings.css.
namespace native_settings
{
VisualPtr BuildHandwritingPage(PageContext &context)
{
    auto selectAction = BindDropdown(context, "handwriting.select_action",
                                     Options({{"commit", L"直接上屏"}, {"copy", L"复制到剪贴板"}}));
    auto actionRow = std::make_shared<SettingRow>(
        MakeTitleBlock(L"选字方式", L"点选识别出的字符时直接输入到当前输入框，或仅复制到剪贴板"),
        std::move(selectAction));
    return skinpreview::BuildPanelPage(context, L"手写识别板", L"打开手写识别板",
                                       L"使用鼠标或触控方式手写输入，自动识别候选汉字", "openHandwritingPanel",
                                       "appearance.theme_handwriting", L"handwriting_board.png",
                                       L"handwriting_board_light.png", std::move(actionRow));
}
} // namespace native_settings
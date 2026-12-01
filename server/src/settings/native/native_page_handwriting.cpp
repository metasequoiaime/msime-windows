#include "settings/native/native_page_skin_common.h"
#include "msime_i18n/i18n.h"

// partials/handwriting-settings.html + modules/handwriting-settings.ts + handwriting-settings.css.
namespace native_settings
{
VisualPtr BuildHandwritingPage(PageContext &context)
{
    return skinpreview::BuildPanelPage(context, msime::i18n::trw(msime::i18n::StringId::settings_nav_handwriting),
                                       msime::i18n::trw(msime::i18n::StringId::settings_handwriting_s_ba578d6e),
                                       msime::i18n::trw(msime::i18n::StringId::settings_handwriting_s_d1c20866),
                                       "openHandwritingPanel", "appearance.theme_handwriting", L"handwriting_board.png",
                                       L"handwriting_board_light.png");
}
} // namespace native_settings
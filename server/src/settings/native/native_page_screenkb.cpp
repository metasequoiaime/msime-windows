#include "settings/native/native_page_skin_common.h"
#include "msime_i18n/i18n.h"

// partials/screenkb-settings.html + modules/screenkb-settings.ts + screenkb-settings.css.
namespace native_settings
{
VisualPtr BuildScreenKeyboardPage(PageContext &context)
{
    return skinpreview::BuildPanelPage(context, msime::i18n::trw(msime::i18n::StringId::settings_nav_screenkb),
                                       msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_c7780601),
                                       msime::i18n::trw(msime::i18n::StringId::settings_screenkb_s_f39f53bf),
                                       "openKeyboardPanel", "appearance.theme_screen_keyboard", L"softkbd.png",
                                       L"softkbd_light.png");
}
} // namespace native_settings
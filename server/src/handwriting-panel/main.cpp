#include "HandwritingPanel.h"

#include "msime_i18n/i18n.h"
#include "msimeui/Application.h"
#include "msimeui/Scene.h"
#include "msimeui/Theme.h"
#include "msimeui/Window.h"
#include "utils/single_instance.h"
#include "utils/surface_theme_config.h"

#include <memory>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int nCmdShow)
{
    CommonUtils::SingleInstanceGuard single_instance(L"Local\\MetasequoiaImeHandwritingPanel.SingleInstance");
    if (!single_instance.is_valid())
        return -1;
    if (single_instance.already_running())
        return 0;

    if (!msimeui::Application::Initialize())
        return -1;

    SurfaceThemeConfig::ApplyConfiguredUiLanguage();
    const bool lightTheme = SurfaceThemeConfig::IsLight("theme_handwriting");
    msimeui::Theme theme;
    if (!lightTheme)
    {
        theme.windowBackground = D2D1::ColorF(0x202027);
        theme.surface = D2D1::ColorF(0x292A31);
        theme.borderStrong = D2D1::ColorF(0x45454F);
        theme.primary = D2D1::ColorF(0x8C55A2);
        theme.primaryFocusStrong = D2D1::ColorF(0xD88BDE);
        theme.textPrimary = D2D1::ColorF(0xF5F5F7);
        theme.textSecondary = D2D1::ColorF(0xB8B8C0);
    }
    msimeui::ThemeManager::SetCurrent(std::move(theme));

    msimeui::Window window(L"msimeui.HandwritingDemo",
                           msime::i18n::trw(msime::i18n::StringId::handwriting_window_title), 980, 650);
    window.SetWindowStyle(WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
    window.SetDragRegionHeight(38.0f);
    window.SetRoundedCorners(true);
    if (!window.Create())
    {
        msimeui::Application::Shutdown();
        return -1;
    }

    auto scene = std::make_unique<msimeui::Scene>();
    scene->SetRoot(std::make_shared<msimeui::HandwritingPanel>(lightTheme));
    window.SetScene(std::move(scene));
    const int result = window.Run(nCmdShow);
    msimeui::Application::Shutdown();
    return result;
}

#pragma once

#include "config/ime_config.h"

#include <algorithm>
#include <cstdlib>

#include <windows.h>

// 设置窗口打开时的尺寸怎么定。只做算术，量屏幕、边框和真正摆放窗口在 settings_app.cpp。
namespace settings_window_size
{
inline constexpr int kMinWidthDip = 600;
inline constexpr int kMinHeightDip = 400;

// 窗口所在显示器的情况，都是物理像素。窗口矩形比看得见的部分多出一圈不可见的缩放边框，
// frame 是多出来的宽和高。
struct Display
{
    SIZE screen{};
    SIZE work{};
    SIZE frame{};
    int dpi = USER_DEFAULT_SCREEN_DPI;
};

// 默认的窗口矩形尺寸：900x710 DIP。唯一的例外是 3840x2160、150% 缩放的屏幕，看得见的部分取 1417x1144。
inline SIZE DefaultSize(const Display &display)
{
    if (display.screen.cx == 3840 && display.screen.cy == 2160 && display.dpi == 144)
        return {1417 + display.frame.cx, 1144 + display.frame.cy};
    return {MulDiv(900, display.dpi, USER_DEFAULT_SCREEN_DPI), MulDiv(710, display.dpi, USER_DEFAULT_SCREEN_DPI)};
}

// 不小于能拖到的最小尺寸，看得见的部分不超出工作区。
inline SIZE FitToDisplay(SIZE size, const Display &display)
{
    const LONG min_width = MulDiv(kMinWidthDip, display.dpi, USER_DEFAULT_SCREEN_DPI);
    const LONG min_height = MulDiv(kMinHeightDip, display.dpi, USER_DEFAULT_SCREEN_DPI);
    return {(std::min)((std::max)(size.cx, min_width), display.work.cx + display.frame.cx),
            (std::min)((std::max)(size.cy, min_height), display.work.cy + display.frame.cy)};
}

// 记下的尺寸是当时那块屏幕的物理像素，换到别的缩放比例上按比例换算，看起来一样大。
inline SIZE ScaleToDpi(const SettingsWindowSize &size, int dpi)
{
    return {MulDiv(size.width, dpi, size.dpi), MulDiv(size.height, dpi, size.dpi)};
}

// 用户有没有改过尺寸。拖到缩放比例不同的屏幕再拖回来会有一两个像素的取整误差，不算改过。
inline bool IsSameSize(const SettingsWindowSize &opened, const SettingsWindowSize &closed)
{
    const SIZE expected = ScaleToDpi(opened, closed.dpi);
    return opened.maximized == closed.maximized && std::abs(expected.cx - closed.width) <= 2 &&
           std::abs(expected.cy - closed.height) <= 2;
}
} // namespace settings_window_size

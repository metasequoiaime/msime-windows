#pragma once

#include <Windows.h>
#include <atomic>

//
// 候选窗口
//
// Here we make initial window size large enough to make sure the horizontal
// candidate window is not cut off in most situations
//
inline constexpr int DEFAULT_WINDOW_HEIGHT = 232;
inline constexpr float DEFAULT_WINDOW_HEIGHT_DIP = static_cast<float>(DEFAULT_WINDOW_HEIGHT);

//
// 托盘区语言栏菜单窗口
inline constexpr int MENU_WINDOW_WIDTH = 240;
inline constexpr int MENU_WINDOW_HEIGHT = 232;

struct HostWindows
{
    std::atomic<HWND> candidate{nullptr};
    std::atomic<HWND> menu{nullptr};
    std::atomic<HWND> toolbar{nullptr};
    std::atomic<HWND> caret_state{nullptr};
};
inline HostWindows host_windows;

#pragma once

#include <Windows.h>

//
// 候选窗口
//
// Here we make initial window size large enough to make sure the horizontal
// candidate window is not cut off in most situations
//
inline constexpr int DEFAULT_WINDOW_HEIGHT = 232;
inline constexpr float DEFAULT_WINDOW_HEIGHT_DIP = static_cast<float>(DEFAULT_WINDOW_HEIGHT);

inline HWND global_hwnd = NULL;

//
// 托盘区语言栏菜单窗口
inline constexpr int MENU_WINDOW_WIDTH = 240;
inline constexpr int MENU_WINDOW_HEIGHT = 232;

inline HWND global_hwnd_menu = NULL;

//
// 悬浮工具栏窗口
//
inline int FTB_WND_WIDTH = 207;
// Content bar height in DIPs. The initial host adds the shadow margin
// separately so the shadow is not clipped.
inline int FTB_WND_HEIGHT = 35;
inline constexpr int FTB_WND_SHADOW_WIDTH = 8;
// Last measured bar size in DIPs (0 until first successful measure).
inline double FTB_CONTENT_WIDTH_DIP = 0.0;
inline double FTB_CONTENT_HEIGHT_DIP = 0.0;
// Off-screen margin (physical px) the host was last placed with, so a resize
// that changes it (shadow toggled) can keep the visible bar where it was.
inline RECT FTB_HOST_INSETS_PX = {};
inline bool FTB_HOST_INSETS_VALID = false;

inline HWND global_hwnd_ftb = NULL;
inline HWND global_hwnd_caret_state = NULL;
inline bool is_global_wnd_caret_state_shown = false;

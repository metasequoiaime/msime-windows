#pragma once

#include <windows.h>

class TrayMenuMouseHook
{
  public:
    using Install = HHOOK (*)();
    using Remove = BOOL(WINAPI *)(HHOOK);

    TrayMenuMouseHook(Install install, Remove remove) : install_(install), remove_(remove)
    {
    }

    void Open()
    {
        if (!hook_)
        {
            hook_ = install_();
        }
    }

    void FollowMenuWindow(UINT message, LPARAM lParam)
    {
        if (message == WM_WINDOWPOSCHANGED && hook_ &&
            (reinterpret_cast<const WINDOWPOS *>(lParam)->flags & SWP_HIDEWINDOW))
        {
            remove_(hook_);
            hook_ = nullptr;
        }
    }

  private:
    Install install_;
    Remove remove_;
    HHOOK hook_ = nullptr;
};

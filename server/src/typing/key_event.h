#pragma once

#include "engine/contracts/windows_ipc.h"

#include <windows.h>

namespace typing
{
struct KeyEvent
{
    UINT keycode = 0;
    WCHAR wch = 0;
    UINT modifiers = 0;
};

struct KeyReply
{
    KeyReply(UINT reply_type) : type(reply_type)
    {
    }

    UINT type;
};
} // namespace typing

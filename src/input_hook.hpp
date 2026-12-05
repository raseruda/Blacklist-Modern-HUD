#pragma once

#include <windows.h>

namespace InputHook
{
    void Init();
    void AttachWindow(HWND hwnd);
    void PollPerFrame();
    void ToggleMenu();
}

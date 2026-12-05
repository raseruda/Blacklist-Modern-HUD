#include "input_hook.hpp"
#include "config.hpp"
#include "hud_scaler.hpp"
#include "logger.hpp"
#include "pattern.hpp"
#include "ultrawide.hpp"

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <xinput.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace Ultrawide
{
    uintptr_t g_GameViewport = 0;
}

namespace
{
    HWND g_SubclassedWnd = nullptr;
    WNDPROC g_OrigWndProc = nullptr;
    bool g_IsUnicodeWnd = false;
    ULONGLONG g_LastToggleMs = 0;
    ULONGLONG g_LastHidScanMs = 0;
    bool g_SawXInput = false;
    RECT g_LastClipRect{};
    bool g_HasClipRect = false;

    using CauseInputEventFn = int(__fastcall*)(uintptr_t, void*, uintptr_t, int, int, float, int, int);
    CauseInputEventFn g_OrigCauseInputEvent = nullptr;

    using SetCursorPosFn = BOOL(WINAPI*)(int, int);
    SetCursorPosFn g_OrigSetCursorPos = nullptr;
    SetCursorPosFn g_OrigRecenterCursorPos = nullptr;

    using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
    ClipCursorFn g_OrigClipCursor = nullptr;

    using SetCursorFn = HCURSOR(WINAPI*)(HCURSOR);
    SetCursorFn g_OrigSetCursor = nullptr;
    HCURSOR g_LastGameCursor = nullptr;

    using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    XInputGetStateFn g_OrigXInputGetState = nullptr;

    bool IsSonyControllerPID(DWORD pid)
    {
        switch (pid)
        {
        case 0x0CE6: // DualSense
        case 0x0DF2: // DualSense Edge
        case 0x05C4: // DualShock 4 v1
        case 0x09CC: // DualShock 4 v2
        case 0x0BA0: // DualShock 4 USB Adapter
        case 0x0268: // DualShock 3
            return true;
        default:
            return false;
        }
    }

    void ScanConnectedControllerHID()
    {
        bool activeXInput = g_SawXInput;
        if (!activeXInput && g_OrigXInputGetState)
        {
            XINPUT_STATE st{};
            for (DWORD idx = 0; idx < 4; ++idx)
            {
                if (g_OrigXInputGetState(idx, &st) == ERROR_SUCCESS)
                {
                    activeXInput = true;
                    break;
                }
            }
        }

        bool foundSonyGamepad = false;
        bool foundNonSonyGamepad = false;

        UINT numDevices = 0;
        if (GetRawInputDeviceList(nullptr, &numDevices, sizeof(RAWINPUTDEVICELIST)) != UINT(-1) && numDevices > 0)
        {
            std::vector<RAWINPUTDEVICELIST> list(numDevices);
            if (GetRawInputDeviceList(list.data(), &numDevices, sizeof(RAWINPUTDEVICELIST)) != UINT(-1))
            {
                for (UINT i = 0; i < numDevices; ++i)
                {
                    if (list[i].dwType != RIM_TYPEHID)
                        continue;

                    RID_DEVICE_INFO rdi{};
                    rdi.cbSize = sizeof(RID_DEVICE_INFO);
                    UINT rdiSize = sizeof(RID_DEVICE_INFO);
                    if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICEINFO, &rdi, &rdiSize) == UINT(-1))
                        continue;

                    // Only inspect Generic Desktop (0x01) Gamepad (0x05) or Joystick (0x04) HID devices
                    // (Ignores Sony headsets/audio dongles such as VID_054C PID_0D5E on UsagePage 12)
                    if (rdi.hid.usUsagePage != 0x01 || (rdi.hid.usUsage != 0x05 && rdi.hid.usUsage != 0x04))
                        continue;

                    if (rdi.hid.dwVendorId == 0x054C && IsSonyControllerPID(rdi.hid.dwProductId))
                        foundSonyGamepad = true;
                    else
                        foundNonSonyGamepad = true;
                }
            }
        }

        if (activeXInput && !foundSonyGamepad)
            Globals::DetectedController.store(1); // Xbox Series
        else if (foundSonyGamepad && !foundNonSonyGamepad && !activeXInput)
            Globals::DetectedController.store(2); // PS5 DualSense
        else if (foundSonyGamepad && !foundNonSonyGamepad)
            Globals::DetectedController.store(2);
        else if (foundNonSonyGamepad || activeXInput)
            Globals::DetectedController.store(1);
    }

    int __fastcall Hook_CauseInputEvent(uintptr_t vp, void* edx, uintptr_t input, int key, int action, float delta, int controller, int a7)
    {
        if (Globals::MenuOpen.load())
        {
            if (ImGui::GetCurrentContext())
            {
                auto& io = ImGui::GetIO();
                // DirectInput mouse buttons/wheel forwarded when menu is open
                if (action == 1 || action == 5)
                {
                    int btn = (key == 1) ? 0 : (key == 2) ? 1 : (key == 4) ? 2 : -1;
                    if (btn >= 0)
                        io.AddMouseButtonEvent(btn, action == 1);
                    else if (action == 1 && (key == 236 || key == 237))
                        io.AddMouseWheelEvent(0.0f, (key == 236) ? 1.0f : -1.0f);
                }
            }
            // Let IST_Release (action == 3) reach the engine so held keys never get stuck!
            if (action == 3)
                return g_OrigCauseInputEvent(vp, edx, input, key, action, delta, controller, a7);
            return 0; // Block new presses/axes while HOME overlay is open
        }
        return g_OrigCauseInputEvent(vp, edx, input, key, action, delta, controller, a7);
    }

    BOOL WINAPI Hook_SetCursorPos(int x, int y)
    {
        if (Globals::MenuOpen.load())
            return TRUE;
        return g_OrigSetCursorPos ? g_OrigSetCursorPos(x, y) : SetCursorPos(x, y);
    }

    BOOL WINAPI Hook_RecenterCursorPos(int x, int y)
    {
        if (Globals::MenuOpen.load())
            return TRUE;
        return g_OrigRecenterCursorPos ? g_OrigRecenterCursorPos(x, y) : SetCursorPos(x, y);
    }

    BOOL WINAPI Hook_ClipCursor(const RECT* lpRect)
    {
        if (Globals::MenuOpen.load())
            return g_OrigClipCursor ? g_OrigClipCursor(nullptr) : ClipCursor(nullptr);
        if (lpRect)
        {
            g_LastClipRect = *lpRect;
            g_HasClipRect = true;
        }
        else
        {
            g_HasClipRect = false;
        }
        return g_OrigClipCursor ? g_OrigClipCursor(lpRect) : ClipCursor(lpRect);
    }

    HCURSOR WINAPI Hook_SetCursor(HCURSOR hCursor)
    {
        if (hCursor)
            g_LastGameCursor = hCursor;
        if (Globals::MenuOpen.load())
            return g_LastGameCursor;
        if (HudScaler::IsActivelyAiming())
            return g_OrigSetCursor ? g_OrigSetCursor(nullptr) : SetCursor(nullptr);
        return g_OrigSetCursor ? g_OrigSetCursor(hCursor) : SetCursor(hCursor);
    }

    DWORD WINAPI Hook_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState)
    {
        DWORD res = g_OrigXInputGetState ? g_OrigXInputGetState(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
        if (res == ERROR_SUCCESS && pState)
        {
            g_SawXInput = true;
            if (Globals::MenuOpen.load())
                std::memset(&pState->Gamepad, 0, sizeof(pState->Gamepad));
        }
        return res;
    }

    void __cdecl Hook_MouseFrame(Mem::Regs& regs)
    {
        Ultrawide::g_GameViewport = regs.esi;
    }

    LRESULT CALLBACK Hook_WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_KEYDOWN && wParam == VK_HOME && ((lParam & (1 << 30)) == 0))
        {
            InputHook::ToggleMenu();
            return 0;
        }

        if (Globals::MenuOpen.load())
        {
            if (ImGui::GetCurrentContext())
                ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);

            switch (msg)
            {
            case WM_KEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
            case WM_CHAR:
            case WM_INPUT:
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_MOUSEWHEEL:
                return 0;
            }
        }
        return g_IsUnicodeWnd
            ? CallWindowProcW(g_OrigWndProc, hwnd, msg, wParam, lParam)
            : CallWindowProcA(g_OrigWndProc, hwnd, msg, wParam, lParam);
    }
}

namespace InputHook
{
    void ToggleMenu()
    {
        ULONGLONG now = GetTickCount64();
        if (now - g_LastToggleMs < 150)
            return;
        g_LastToggleMs = now;

        bool open = !Globals::MenuOpen.load();
        Globals::MenuOpen.store(open);

        if (open)
        {
            if (g_OrigClipCursor)
                g_OrigClipCursor(nullptr);
            else
                ClipCursor(nullptr);
            if (Globals::GameWindow)
            {
                RECT rc{};
                if (GetClientRect(Globals::GameWindow, &rc))
                {
                    POINT pt{ (rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2 };
                    ClientToScreen(Globals::GameWindow, &pt);
                    if (g_OrigSetCursorPos) g_OrigSetCursorPos(pt.x, pt.y);
                    else SetCursorPos(pt.x, pt.y);
                }
            }
        }
        else
        {
            Config::Save();
            if (Globals::GameWindow)
                SetFocus(Globals::GameWindow);
            if (g_HasClipRect)
            {
                if (g_OrigClipCursor) g_OrigClipCursor(&g_LastClipRect);
                else ClipCursor(&g_LastClipRect);
            }
            if (g_LastGameCursor)
            {
                if (g_OrigSetCursor) g_OrigSetCursor(g_LastGameCursor);
                else SetCursor(g_LastGameCursor);
            }
        }
    }

    void AttachWindow(HWND hwnd)
    {
        if (!hwnd || hwnd == g_SubclassedWnd)
            return;
        Globals::GameWindow = hwnd;
        g_SubclassedWnd = hwnd;
        g_IsUnicodeWnd = (IsWindowUnicode(hwnd) != FALSE);
        g_OrigWndProc = reinterpret_cast<WNDPROC>(
            g_IsUnicodeWnd
                ? SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Hook_WndProc))
                : SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Hook_WndProc)));
    }

    void PollPerFrame()
    {
        // Fallback edge-trigger check for HOME in case raw/DirectInput swallows WM_KEYDOWN
        if (Globals::GameWindow && GetForegroundWindow() == Globals::GameWindow)
        {
            if (GetAsyncKeyState(VK_HOME) & 1)
                ToggleMenu();
        }

        // Sync real mouse position & buttons for ImGui regardless of game DirectInput capture
        if (Globals::MenuOpen.load() && ImGui::GetCurrentContext() && Globals::GameWindow)
        {
            auto& io = ImGui::GetIO();
            io.MouseDrawCursor = true;
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(Globals::GameWindow, &pt))
                io.AddMousePosEvent(static_cast<float>(pt.x), static_cast<float>(pt.y));
            io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
            io.AddMouseButtonEvent(1, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
            io.AddMouseButtonEvent(2, (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
        }
        else if (ImGui::GetCurrentContext())
        {
            ImGui::GetIO().MouseDrawCursor = false;
        }

        static bool s_WasAiming = false;
        const bool nowAiming = !Globals::MenuOpen.load() && HudScaler::IsActivelyAiming();
        if (s_WasAiming && !nowAiming && !Globals::MenuOpen.load() && g_LastGameCursor)
        {
            if (g_OrigSetCursor) g_OrigSetCursor(g_LastGameCursor);
            else SetCursor(g_LastGameCursor);
        }
        s_WasAiming = nowAiming;

        // Periodic HID scan every 2s for Auto-Detect (DualSense vs Xbox Series)
        ULONGLONG now = GetTickCount64();
        if (now - g_LastHidScanMs >= 2000)
        {
            g_LastHidScanMs = now;
            ScanConnectedControllerHID();
        }

        Config::FlushIfDirty();
    }

    void Init()
    {
        // UWindowsViewport vtable CauseInputEvent (+0x78)
        uintptr_t pCause = 0;
        if (auto pVpCtor = Mem::FindPattern("C7 06 ? ? ? ? C7 46 28 ? ? ? ? C7 46 2C ? ? ? ? 89 9E 30 08 00 00"))
        {
            auto* vtable = *reinterpret_cast<uintptr_t**>(pVpCtor + 2);
            pCause = vtable[0x78 / 4];
            Mem::HookFunction(pCause, &Hook_CauseInputEvent, g_OrigCauseInputEvent);
        }
        Logger::LogHook("InputHook.CauseInputEvent", pCause);

        // Capture GameViewport pointer each frame
        auto pMouseFrame = Mem::FindPattern("83 BE 4C 08 00 00 00 74 10 66 C7 85 FD FE FF FF");
        if (pMouseFrame)
            Mem::CreateMidHook(pMouseFrame, 7, Hook_MouseFrame);
        Logger::LogHook("InputHook.MouseFrame", pMouseFrame);

        g_OrigSetCursor = reinterpret_cast<SetCursorFn>(
            Mem::HookIAT(GetModuleHandleW(nullptr), "USER32.DLL", "SetCursor", &Hook_SetCursor));

        if (!Globals::FusionFixPresent)
        {
            g_OrigSetCursorPos = reinterpret_cast<SetCursorPosFn>(
                Mem::HookIAT(GetModuleHandleW(nullptr), "USER32.DLL", "SetCursorPos", &Hook_SetCursorPos));
            g_OrigClipCursor = reinterpret_cast<ClipCursorFn>(
                Mem::HookIAT(GetModuleHandleW(nullptr), "USER32.DLL", "ClipCursor", &Hook_ClipCursor));

            if (auto pRecenter = Mem::FindPattern("51 52 FF 15 ? ? ? ? 83 BD ? ? ? ? 00 74 5E"))
            {
                g_OrigRecenterCursorPos = *reinterpret_cast<SetCursorPosFn*>(*reinterpret_cast<uintptr_t*>(pRecenter + 4));
                Mem::MakeCALL(pRecenter + 2, &Hook_RecenterCursorPos, 1);
            }
        }

        // XInputGetState (also try ordinal 2 if imported by ordinal)
        g_OrigXInputGetState = reinterpret_cast<XInputGetStateFn>(
            Mem::HookIAT(GetModuleHandleW(nullptr), "XINPUT1_3.dll", "XInputGetState", &Hook_XInputGetState, 2));

        ScanConnectedControllerHID();
    }
}

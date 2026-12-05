#include <windows.h>
#include <MinHook.h>
#include <filesystem>
#include <mutex>

#include "config.hpp"
#include "localization.hpp"
#include "logger.hpp"
#include "pattern.hpp"
#include "vfs_hook.hpp"
#include "vram_swap.hpp"
#include "ultrawide.hpp"
#include "hud_scaler.hpp"
#include "input_hook.hpp"
#include "overlay_ui.hpp"

void InitVersionProxy();

namespace
{
    std::once_flag g_InitOnce;
    std::once_flag g_HookOnce;

    using GetSystemTimeAsFileTimeFn = VOID(WINAPI*)(LPFILETIME);
    GetSystemTimeAsFileTimeFn g_OrigGetSystemTimeAsFileTime = nullptr;

    using SetProcessAffinityMaskFn = BOOL(WINAPI*)(HANDLE, DWORD_PTR);
    SetProcessAffinityMaskFn g_OrigSetProcessAffinityMask = nullptr;

    BOOL WINAPI Hook_SetProcessAffinityMask(HANDLE hProcess, DWORD_PTR dwMask)
    {
        if (hProcess == GetCurrentProcess())
        {
            DWORD_PTR procMask = 0, sysMask = 0;
            if (GetProcessAffinityMask(GetCurrentProcess(), &procMask, &sysMask) && sysMask)
                return g_OrigSetProcessAffinityMask(hProcess, sysMask);
        }
        return g_OrigSetProcessAffinityMask(hProcess, dwMask);
    }

    bool IsTargetGameExecutable(std::wstring& outName)
    {
        wchar_t path[MAX_PATH]{};
        if (!GetModuleFileNameW(nullptr, path, MAX_PATH))
            return false;
        std::filesystem::path p(path);
        Globals::ExeDir = p.parent_path();
        outName = p.filename().wstring();
        return _wcsicmp(outName.c_str(), L"Blacklist_DX11_game.exe") == 0 ||
               _wcsicmp(outName.c_str(), L"Blacklist_game.exe") == 0;
    }

    void InstallModCore()
    {
        std::call_once(g_InitOnce, []()
        {
            SetProcessDPIAware();

            Globals::FusionFixPresent = (GetModuleHandleW(L"SplinterCellBlacklist.FusionFix.asi") != nullptr);
            Globals::AssetsDir = Globals::ExeDir / L"BlacklistModernHUD" / L"assets";
            Globals::IniPath   = Globals::ExeDir / L"BlacklistModernHUD.ini";

            Logger::Init(Globals::ExeDir / L"BlacklistModernHUD.log");
            Logger::Log("Process: %s | DX9=%d | FusionFixPresent=%d",
                        Globals::ExeDir.string().c_str(), Globals::IsDX9 ? 1 : 0, Globals::FusionFixPresent ? 1 : 0);

            Config::Load();
            Localization::Init();

            MH_Initialize();

            // Unlock all logical CPU cores (prevents Ubisoft artificial affinity stutter)
            Mem::HookFunction(reinterpret_cast<uintptr_t>(&SetProcessAffinityMask),
                              &Hook_SetProcessAffinityMask, g_OrigSetProcessAffinityMask);

            // Preload DDS payloads for instant VRAM texture hot-swap
            VRAMSwap::InitPayloads();

            // VFS override (if FusionFix isn't already hooking FFileManagerArc/Linear exclusively)
            if (!Globals::FusionFixPresent)
                VFS::Init();

            // Ultrawide, FOV, Scaleform matrix projection, and scene HUD/Subtitle update hook
            Ultrawide::Init();

            // Granular HUD, Menu, and Subtitle scaler (Scaleform DisplayObject transform)
            HudScaler::Init();

            // Graphics Overlay (DX11 / DX9) + Input isolation
            OverlayUI::Init();
            InputHook::Init();
            Logger::Log("Initialization complete.");
        });
    }

    VOID WINAPI Hook_GetSystemTimeAsFileTime(LPFILETIME lpSystemTimeAsFileTime)
    {
        if (g_OrigGetSystemTimeAsFileTime)
            g_OrigGetSystemTimeAsFileTime(lpSystemTimeAsFileTime);
        else
            GetSystemTimeAsFileTime(lpSystemTimeAsFileTime);

        // Wait until the executable's .text section is unpacked/initialized (matching FusionFix startup site)
        static bool s_Ready = false;
        if (!s_Ready)
        {
            if (Mem::FindPattern("0F 84 ? ? ? ? 56 56 56 68 ? ? ? ? 68 ? ? ? ? 68 ? ? ? ? E8 ? ? ? ? 83 C4 18 50 8D 8D"))
            {
                s_Ready = true;
                InstallModCore();
            }
        }
    }
}

extern "C" void __cdecl InitializeASI()
{
    std::call_once(g_HookOnce, []()
    {
        std::wstring exeName;
        if (!IsTargetGameExecutable(exeName))
            return;
        Globals::IsDX9 = (_wcsicmp(exeName.c_str(), L"Blacklist_game.exe") == 0);
        g_OrigGetSystemTimeAsFileTime = reinterpret_cast<GetSystemTimeAsFileTimeFn>(
            Mem::HookIAT(GetModuleHandleW(nullptr), "KERNEL32.dll", "GetSystemTimeAsFileTime", &Hook_GetSystemTimeAsFileTime));
        // If GetSystemTimeAsFileTime IAT hook wasn't found (unexpected), fallback to a worker thread outside loader lock
        if (!g_OrigGetSystemTimeAsFileTime)
        {
            CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
                Sleep(100);
                InstallModCore();
                return 0;
            }, nullptr, 0, nullptr);
        }
    });
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hModule);
        Globals::SelfModule = hModule;
        InitVersionProxy();

        std::wstring exeName;
        if (IsTargetGameExecutable(exeName))
        {
            Globals::IsDX9 = (_wcsicmp(exeName.c_str(), L"Blacklist_game.exe") == 0);
            InitializeASI();
        }
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        Config::Save();
        Logger::Close();
    }
    return TRUE;
}

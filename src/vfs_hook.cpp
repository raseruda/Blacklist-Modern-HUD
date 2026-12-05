#include "vfs_hook.hpp"
#include "config.hpp"
#include "logger.hpp"
#include "pattern.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace
{
    struct FString
    {
        char* data = nullptr;
        int32_t count = 0;
        int32_t max = 0;

        std::string_view view() const
        {
            return (data && count > 1) ? std::string_view(data, static_cast<size_t>(count - 1)) : std::string_view{};
        }
    };

    struct FFileManager
    {
        uintptr_t* vtable() { return *reinterpret_cast<uintptr_t**>(this); }
        FFileManager* Inner() { return *reinterpret_cast<FFileManager**>(reinterpret_cast<uintptr_t>(this) + 4); }
    };

    using NormalizeNameFn     = FString* (__stdcall*)(FString* out, const char* path, int32_t packagesByName);
    using FStringDestructorFn = void(__thiscall*)(FString* str);

    NormalizeNameFn     g_NormalizeName = nullptr;
    FStringDestructorFn g_FStringDestructor = nullptr;

    std::unordered_map<std::string, std::string> g_PackagePaths;   // ".ext" -> "..\..\data\..."
    std::unordered_map<std::string, std::string> g_HudOverrides;   // normalized lower rel -> "BlacklistModernHUD\assets\HUD\..."
    std::string g_UiSystemOverride;                                 // "BlacklistModernHUD\assets\config\UISystem.ini"

    constexpr const char* kControllerNames[20] = {
        "icon_ik_joy1.dds",
        "icon_ik_joy2.dds",
        "icon_ik_joy3.dds",
        "icon_ik_joy4.dds",
        "icon_ik_joy5.dds",
        "icon_ik_joy6.dds",
        "icon_ik_joy7.dds",
        "icon_ik_joy8.dds",
        "icon_ik_joy9.dds",
        "icon_ik_joy10.dds",
        "icon_ik_joy11.dds",
        "icon_ik_joy12.dds",
        "icon_ik_joy13.dds",
        "icon_ik_joy14.dds",
        "icon_ik_joy15.dds",
        "icon_ik_joy16.dds",
        "icon_ik_dpad.dds",
        "icon_ik_analogup.dds",
        "icon_ik_up.dds",
        "icon_misc_dpad_leftright.dds"
    };

    constexpr const char* kControllerCanonical[20] = {
        "ICON_IK_JOY1.dds",
        "ICON_IK_JOY2.dds",
        "ICON_IK_JOY3.dds",
        "ICON_IK_JOY4.dds",
        "ICON_IK_JOY5.dds",
        "ICON_IK_JOY6.dds",
        "ICON_IK_JOY7.dds",
        "ICON_IK_JOY8.dds",
        "ICON_IK_JOY9.dds",
        "ICON_IK_JOY10.dds",
        "ICON_IK_JOY11.dds",
        "ICON_IK_JOY12.dds",
        "ICON_IK_JOY13.dds",
        "ICON_IK_JOY14.dds",
        "ICON_IK_JOY15.dds",
        "ICON_IK_JOY16.dds",
        "ICON_IK_DPAD.dds",
        "ICON_IK_ANALOGUP.dds",
        "ICON_IK_UP.dds",
        "ICON_MISC_DPAD_LEFTRIGHT.dds"
    };

    constexpr const char* kReticleNames[19] = {
        "hud_reticles_hud_reticles.dds",
        "hud_reticles_i17.dds",
        "hud_reticles_reddot16_g.dds",
        "hud_reticles_ret_01.dds",
        "hud_reticles_ret_01b.dds",
        "hud_reticles_ret_02b.dds",
        "hud_reticles_ret_03.dds",
        "hud_reticles_ret_04.dds",
        "hud_reticles_ret_06.dds",
        "ret_arrow.dds",
        "ret_dot.dds",
        "ret_hitmark.dds",
        "ret_laserdot.dds",
        "ret_linelong.dds",
        "ret_linelongother.dds",
        "ret_lineshort.dds",
        "ret_notarget.dds",
        "ret_shotgun.dds",
        "ret_triangle.dds"
    };

    constexpr const char* kReticleCanonical[19] = {
        "HUD_Reticles_HUD_Reticles.dds",
        "HUD_Reticles_I17.dds",
        "HUD_Reticles_RedDot16_G.dds",
        "HUD_Reticles_Ret_01.dds",
        "HUD_Reticles_Ret_01b.dds",
        "HUD_Reticles_Ret_02b.dds",
        "HUD_Reticles_Ret_03.dds",
        "HUD_Reticles_Ret_04.dds",
        "HUD_Reticles_Ret_06.dds",
        "Ret_Arrow.dds",
        "Ret_Dot.dds",
        "Ret_HitMark.dds",
        "Ret_LaserDot.dds",
        "Ret_LineLong.dds",
        "Ret_LineLongOther.dds",
        "Ret_LineShort.dds",
        "Ret_NoTarget.dds",
        "Ret_ShotGun.dds",
        "Ret_Triangle.dds"
    };

    // Pre-built path strings so ResolveOverride returns stable pointers with zero heap churn
    std::array<std::string, 20> g_CtrlPaths[3]; // 0=XboxSeries, 1=PS5, 2=Original
    std::array<std::string, 19> g_RetPaths[4];  // 0=Minimalist, 1=Crosshair, 2=DotOnly, 3=Original

    std::string ToLowerBackslash(std::string_view sv)
    {
        std::string s(sv);
        for (char& c : s)
        {
            if (c == '/')
                c = '\\';
            else
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        while (s.rfind(".\\", 0) == 0)
            s.erase(0, 2);
        while (s.rfind("..\\", 0) == 0)
            s.erase(0, 3);
        if (s.rfind("data\\", 0) == 0)
            s.erase(0, 5);
        else if (s.rfind("system\\", 0) == 0)
            s.erase(0, 7);
        return s;
    }

    void ReadPackagePaths()
    {
        std::ifstream ini(Globals::ExeDir / "Blacklist.ini");
        std::string line;
        bool coreSystem = false;
        while (std::getline(ini, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (!line.empty() && line[0] == '[')
            {
                coreSystem = (_stricmp(line.c_str(), "[Core.System]") == 0);
            }
            else if (coreSystem && _strnicmp(line.c_str(), "Paths=", 6) == 0)
            {
                std::string val = line.substr(6);
                auto pos = val.rfind("\\*.");
                if (pos != std::string::npos)
                {
                    std::string ext = val.substr(pos + 2);
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    g_PackagePaths.try_emplace(ext, val.substr(0, pos));
                }
            }
        }
    }

    void IndexAssets()
    {
        std::error_code ec;

        // UISystem.ini
        auto uiIni = Globals::AssetsDir / "config" / "UISystem.ini";
        if (std::filesystem::is_regular_file(uiIni, ec))
            g_UiSystemOverride = "BlacklistModernHUD\\assets\\config\\UISystem.ini";

        // Controller packs
        const char* ctrlDirs[3] = { "XboxSeries", "PS5", "Original" };
        for (int p = 0; p < 3; ++p)
        {
            for (int i = 0; i < 20; ++i)
            {
                auto disk = Globals::AssetsDir / "Controller" / ctrlDirs[p] / kControllerCanonical[i];
                if (std::filesystem::is_regular_file(disk, ec))
                {
                    g_CtrlPaths[p][i] = std::string("BlacklistModernHUD\\assets\\Controller\\") + ctrlDirs[p] + "\\" + kControllerCanonical[i];
                }
            }
        }

        // Reticle packs
        const char* retDirs[4] = { "Minimalist", "Crosshair", "DotOnly", "Original" };
        for (int p = 0; p < 4; ++p)
        {
            for (int i = 0; i < 19; ++i)
            {
                auto disk = Globals::AssetsDir / "Reticles" / retDirs[p] / kReticleCanonical[i];
                if (std::filesystem::is_regular_file(disk, ec))
                {
                    g_RetPaths[p][i] = std::string("BlacklistModernHUD\\assets\\Reticles\\") + retDirs[p] + "\\" + kReticleCanonical[i];
                }
            }
        }

        // Extra HUD textures (radar, infinity, etc.)
        auto hudRoot = Globals::AssetsDir / "HUD";
        if (std::filesystem::is_directory(hudRoot, ec))
        {
            for (auto& entry : std::filesystem::recursive_directory_iterator(hudRoot, ec))
            {
                if (!entry.is_regular_file(ec))
                    continue;
                auto rel = std::filesystem::relative(entry.path(), hudRoot, ec).string();
                auto key = ToLowerBackslash(rel);
                g_HudOverrides[key] = "BlacklistModernHUD\\assets\\HUD\\" + rel;
            }
        }
    }

    const char* MatchNormalized(const std::string& norm)
    {
        if (norm.empty())
            return nullptr;

        // 1. UISystem.ini HD Vector & GlyphCache upgrade
        if (Config::Get().hdVectorFontCache && !g_UiSystemOverride.empty())
        {
            if (norm == "uisystem.ini" || norm == "config\\uisystem.ini")
                return g_UiSystemOverride.c_str();
        }

        // Split directory & filename
        auto slash = norm.find_last_of('\\');
        std::string_view dir = (slash != std::string::npos) ? std::string_view(norm).substr(0, slash) : std::string_view{};
        std::string_view file = (slash != std::string::npos) ? std::string_view(norm).substr(slash + 1) : std::string_view(norm);

        // 2. Controller icons across all Flash texture folders (SC6IconsPC, Menu_Controls, MissionPrep, etc.)
        if (dir.find("flash\\textures\\") != std::string_view::npos || dir.find("flash\\pc_textures\\") != std::string_view::npos)
        {
            for (int i = 0; i < 20; ++i)
            {
                if (file == kControllerNames[i])
                {
                    int packIdx = Config::EffectiveControllerPack() - 1; // 0=XboxSeries, 1=PS5, 2=Original
                    if (packIdx < 0 || packIdx > 2) packIdx = 0;
                    if (!g_CtrlPaths[packIdx][i].empty())
                        return g_CtrlPaths[packIdx][i].c_str();
                }
            }
        }

        // 3. Reticles
        if (dir.find("hud_reticles") != std::string_view::npos)
        {
            for (int i = 0; i < 19; ++i)
            {
                if (file == kReticleNames[i])
                {
                    int style = std::clamp(Config::Get().reticleStyle, 0, 3);
                    if (!g_RetPaths[style][i].empty())
                        return g_RetPaths[style][i].c_str();
                }
            }
        }

        // 4. General HD HUD overrides
        if (auto it = g_HudOverrides.find(norm); it != g_HudOverrides.end())
            return it->second.c_str();

        return nullptr;
    }

    // FFileManagerArc + tail FFileManagerWindows hooks
    using ArcLookupFn      = void* (__fastcall*)(void*, void*, const char*);
    using ArcIsAvailableFn = int32_t(__fastcall*)(void*, void*, const char*);
    ArcLookupFn      g_OrigArcLookup = nullptr;
    ArcIsAvailableFn g_OrigArcIsAvailable = nullptr;

    using WinCreateFileReaderFn = void* (__fastcall*)(void*, void*, const char*, int32_t, void*, int32_t);
    using WinFileSizeFn         = int32_t(__fastcall*)(void*, void*, const char*, int32_t);
    using WinFileExistsFn       = int32_t(__fastcall*)(void*, void*, const char*, int32_t*);
    using WinFileTimeFn         = int32_t(__fastcall*)(void*, void*, const char*, int32_t);

    WinCreateFileReaderFn g_OrigWinCreateFileReader = nullptr;
    WinFileSizeFn         g_OrigWinFileSize = nullptr;
    WinFileExistsFn       g_OrigWinFileExists = nullptr;
    WinFileTimeFn         g_OrigWinFileTime = nullptr;
    std::once_flag        g_WinHookOnce;

    void* __fastcall Hook_WinCreateFileReader(void* fm, void* edx, const char* path, int32_t flags, void* err, int32_t bufSz)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return g_OrigWinCreateFileReader(fm, edx, ov, flags, err, bufSz);
        return g_OrigWinCreateFileReader(fm, edx, path, flags, err, bufSz);
    }

    int32_t __fastcall Hook_WinFileSize(void* fm, void* edx, const char* path, int32_t flags)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return g_OrigWinFileSize(fm, edx, ov, flags);
        return g_OrigWinFileSize(fm, edx, path, flags);
    }

    int32_t __fastcall Hook_WinFileExists(void* fm, void* edx, const char* path, int32_t* out)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return g_OrigWinFileExists(fm, edx, ov, out);
        return g_OrigWinFileExists(fm, edx, path, out);
    }

    int32_t __fastcall Hook_WinFileTime(void* fm, void* edx, const char* path, int32_t a3)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return g_OrigWinFileTime(fm, edx, ov, a3);
        return g_OrigWinFileTime(fm, edx, path, a3);
    }

    void EnsureTailWindowsHook(void* fm)
    {
        std::call_once(g_WinHookOnce, [fm]()
        {
            auto* cur = static_cast<FFileManager*>(fm);
            while (cur && cur->Inner())
                cur = cur->Inner();
            if (!cur)
                return;
            auto* vt = cur->vtable();
            Mem::HookFunction(vt[0x10 / 4], &Hook_WinCreateFileReader, g_OrigWinCreateFileReader);
            Mem::HookFunction(vt[0x18 / 4], &Hook_WinFileSize, g_OrigWinFileSize);
            Mem::HookFunction(vt[0x5C / 4], &Hook_WinFileExists, g_OrigWinFileExists);
            Mem::HookFunction(vt[0x8C / 4], &Hook_WinFileTime, g_OrigWinFileTime);
            Logger::Log("VFS: Hooked tail FFileManagerWindows (vtable=0x%08X)", reinterpret_cast<uintptr_t>(vt));
        });
    }

    void* __fastcall Hook_ArcLookup(void* fm, void* edx, const char* path)
    {
        EnsureTailWindowsHook(fm);
        if (VFS::ResolveOverride(path))
            return nullptr;
        return g_OrigArcLookup(fm, edx, path);
    }

    int32_t __fastcall Hook_ArcIsAvailable(void* fm, void* edx, const char* path)
    {
        if (VFS::ResolveOverride(path))
            return 1;
        return g_OrigArcIsAvailable(fm, edx, path);
    }

    // FFileManagerLinear hooks
    using LinCreateFileReaderFn = void* (__fastcall*)(void*, void*, const char*, int32_t, void*, int32_t);
    using LinFileSizeFn         = int32_t(__fastcall*)(void*, void*, const char*, int32_t);
    using LinResolveAliasFn     = const char* (__fastcall*)(void*, void*, const char*);
    using LinFileExistsFn       = int32_t(__fastcall*)(void*, void*, const char*, int32_t*);
    using LinFileTimeFn         = int32_t(__fastcall*)(void*, void*, const char*, int32_t);

    LinCreateFileReaderFn g_OrigLinCreateFileReader = nullptr;
    LinFileSizeFn         g_OrigLinFileSize = nullptr;
    LinResolveAliasFn     g_OrigLinResolveAlias = nullptr;
    LinFileExistsFn       g_OrigLinFileExists = nullptr;
    LinFileTimeFn         g_OrigLinFileTime = nullptr;

    template<size_t Offset, typename R, typename... Args>
    R CallInner(void* fm, const char* path, Args... args)
    {
        auto inner = static_cast<FFileManager*>(fm)->Inner();
        return reinterpret_cast<R(__thiscall*)(void*, const char*, Args...)>(inner->vtable()[Offset / 4])(inner, path, args...);
    }

    void* __fastcall Hook_LinCreateFileReader(void* fm, void* edx, const char* path, int32_t flags, void* err, int32_t bufSz)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return CallInner<0x10, void*>(fm, ov, flags, err, bufSz);
        return g_OrigLinCreateFileReader(fm, edx, path, flags, err, bufSz);
    }

    int32_t __fastcall Hook_LinFileSize(void* fm, void* edx, const char* path, int32_t flags)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return CallInner<0x18, int32_t>(fm, ov, flags);
        return g_OrigLinFileSize(fm, edx, path, flags);
    }

    const char* __fastcall Hook_LinResolveAlias(void* fm, void* edx, const char* path)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return ov;
        return g_OrigLinResolveAlias(fm, edx, path);
    }

    int32_t __fastcall Hook_LinFileExists(void* fm, void* edx, const char* path, int32_t* out)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return CallInner<0x5C, int32_t>(fm, ov, out);
        return g_OrigLinFileExists(fm, edx, path, out);
    }

    int32_t __fastcall Hook_LinFileTime(void* fm, void* edx, const char* path, int32_t a3)
    {
        if (auto ov = VFS::ResolveOverride(path))
            return CallInner<0x8C, int32_t>(fm, ov, a3);
        return g_OrigLinFileTime(fm, edx, path, a3);
    }
}

namespace VFS
{
    static std::atomic<int> g_LogCount{ 0 };

    static const char* LogAndReturn(const char* orig, const char* ov)
    {
        int n = g_LogCount.fetch_add(1);
        if (n < 30)
            Logger::Log("VFS Override [%d]: '%s' -> '%s'", n + 1, orig, ov);
        return ov;
    }

    const char* ResolveOverride(const char* path)
    {
        if (!path || !*path)
            return nullptr;
        if (_strnicmp(path, "BlacklistModernHUD\\", 19) == 0 || _strnicmp(path, "BlacklistModernHUD/", 19) == 0)
            return nullptr;

        if (auto res = MatchNormalized(ToLowerBackslash(path)))
            return LogAndReturn(path, res);

        if (g_NormalizeName && g_FStringDestructor)
        {
            FString normalized{};
            g_NormalizeName(&normalized, path, 1);
            std::string norm = ToLowerBackslash(normalized.view());
            g_FStringDestructor(&normalized);
            if (auto res = MatchNormalized(norm))
                return LogAndReturn(path, res);
        }
        return nullptr;
    }

    void Init()
    {
        ReadPackagePaths();
        IndexAssets();
        Logger::Log("VFS Indexed: UISystem=%s, HUDExtras=%zu",
                    g_UiSystemOverride.empty() ? "none" : "OK", g_HudOverrides.size());

        auto pNorm = Mem::FindPattern("6A 01 57 8D 4D E8 51 8B 4C 96 2C E8", 11);
        Logger::LogHook("VFS.NormalizeName", pNorm);
        if (pNorm)
            g_NormalizeName = reinterpret_cast<NormalizeNameFn>(Mem::GetBranchTarget(pNorm));

        auto pDtor = Mem::FindPattern("C7 45 FC FF FF FF FF 8D 4D E8 E8 ? ? ? ? 8B 8E 4C 01 00 00", 10);
        Logger::LogHook("VFS.FStringDtor", pDtor);
        if (pDtor)
            g_FStringDestructor = reinterpret_cast<FStringDestructorFn>(Mem::GetBranchTarget(pDtor));

        auto pArcCtor = Mem::FindPattern("C7 06 ? ? ? ? E8 ? ? ? ? B9 01 00");
        auto pArcLookup = Mem::FindPattern("55 8B EC 6A FF 68 ? ? ? ? 64 A1 ? ? ? ? 50 83 EC 1C 53 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 ? ? ? ? 8B F1 8B 45 08");
        Logger::LogHook("VFS.ArcCtor", pArcCtor);
        Logger::LogHook("VFS.ArcLookup", pArcLookup);
        if (pArcCtor && pArcLookup)
        {
            auto arcVTable = *reinterpret_cast<uintptr_t**>(pArcCtor + 2);
            Mem::HookFunction(pArcLookup, &Hook_ArcLookup, g_OrigArcLookup);
            Mem::HookFunction(arcVTable[0xA0 / 4], &Hook_ArcIsAvailable, g_OrigArcIsAvailable);
        }

        auto pLinCtor = Mem::FindPattern("C7 06 ? ? ? ? 89 7E 0C 89 4D 08");
        Logger::LogHook("VFS.LinearCtor", pLinCtor);
        if (pLinCtor)
        {
            auto linVTable = *reinterpret_cast<uintptr_t**>(pLinCtor + 2);
            Mem::HookFunction(linVTable[0x10 / 4], &Hook_LinCreateFileReader, g_OrigLinCreateFileReader);
            Mem::HookFunction(linVTable[0x18 / 4], &Hook_LinFileSize, g_OrigLinFileSize);
            Mem::HookFunction(linVTable[0x4C / 4], &Hook_LinResolveAlias, g_OrigLinResolveAlias);
            Mem::HookFunction(linVTable[0x5C / 4], &Hook_LinFileExists, g_OrigLinFileExists);
            Mem::HookFunction(linVTable[0x8C / 4], &Hook_LinFileTime, g_OrigLinFileTime);
        }
    }
}

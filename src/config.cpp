#include "config.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace
{
    ModConfig g_Config;
    std::atomic<bool> g_Dirty{ false };
    ULONGLONG g_LastDirtyTime = 0;

    float ClampF(float v, float lo, float hi)
    {
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }

    int ClampI(int v, int lo, int hi)
    {
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }

    float ReadFloat(const wchar_t* sec, const wchar_t* key, float def, float lo, float hi)
    {
        wchar_t buf[64]{};
        GetPrivateProfileStringW(sec, key, L"", buf, 64, Globals::IniPath.c_str());
        if (!buf[0])
            return def;
        return ClampF(static_cast<float>(_wtof(buf)), lo, hi);
    }

    int ReadInt(const wchar_t* sec, const wchar_t* key, int def, int lo, int hi)
    {
        int val = GetPrivateProfileIntW(sec, key, def, Globals::IniPath.c_str());
        return ClampI(val, lo, hi);
    }

    void WriteFloat(const wchar_t* sec, const wchar_t* key, float val)
    {
        wchar_t buf[64]{};
        swprintf_s(buf, L"%.3f", val);
        WritePrivateProfileStringW(sec, key, buf, Globals::IniPath.c_str());
    }

    void WriteInt(const wchar_t* sec, const wchar_t* key, int val)
    {
        wchar_t buf[32]{};
        swprintf_s(buf, L"%d", val);
        WritePrivateProfileStringW(sec, key, buf, Globals::IniPath.c_str());
    }
}

namespace Config
{
    ModConfig& Get()
    {
        return g_Config;
    }

    void ResetDefaults()
    {
        g_Config = ModConfig{};
        MarkDirty();
    }

    void Load()
    {
        if (Globals::IniPath.empty())
            return;

        if (!std::filesystem::exists(Globals::IniPath))
        {
            Save();
            return;
        }

        g_Config.languageMode            = ReadInt(L"General", L"LanguageMode", 0, 0, 16);

        g_Config.reticleStyle            = ReadInt(L"Visual", L"ReticleStyle", 0, 0, 3);
        g_Config.reticleScale            = ReadFloat(L"Visual", L"ReticleScale", 0.85f, 0.25f, 1.50f);
        g_Config.hdVectorFontCache       = ReadInt(L"Visual", L"HDVectorFontCache", 1, 0, 1) != 0;

        g_Config.globalHudScale          = ReadFloat(L"HUDScale", L"GlobalHudScale", 0.80f, 0.50f, 1.50f);
        g_Config.radarScale              = ReadFloat(L"HUDScale", L"RadarScale", 1.00f, 0.50f, 1.50f);
        g_Config.gadgetsAmmoScale        = ReadFloat(L"HUDScale", L"GadgetsAmmoScale", 1.00f, 0.50f, 1.50f);
        g_Config.hostilesObjectivesScale = ReadFloat(L"HUDScale", L"HostilesObjectivesScale", 1.00f, 0.50f, 1.50f);
        g_Config.worldIconsScale         = ReadFloat(L"HUDScale", L"WorldIconsScale", 0.90f, 0.50f, 1.50f);
        g_Config.menusTextScale          = ReadFloat(L"HUDScale", L"MenusTextScale", 1.00f, 0.50f, 1.50f);

        g_Config.subtitleScale           = ReadFloat(L"Subtitles", L"SubtitleScale", 1.00f, 0.50f, 2.00f);
        g_Config.subtitleBottomOffset    = ReadFloat(L"Subtitles", L"SubtitleBottomOffset", 0.0f, -250.0f, 100.0f);

        g_Config.controllerIconMode      = ReadInt(L"Controller", L"ControllerIconMode", 0, 0, 3);

        g_Config.ultrawideEnabled        = ReadInt(L"Ultrawide", L"UltrawideEnabled", 1, 0, 1) != 0;
        g_Config.ultrawideHudMode        = ReadInt(L"Ultrawide", L"UltrawideHudMode", 0, 0, 2);
        g_Config.customHudAspect         = ReadFloat(L"Ultrawide", L"CustomHudAspect", 2.388889f, 1.333333f, 3.555556f);
        g_Config.fovMultiplier           = ReadFloat(L"Ultrawide", L"FOVMultiplier", 1.00f, 0.75f, 1.40f);
    }

    void Save()
    {
        if (Globals::IniPath.empty())
            return;

        WriteInt(L"General", L"LanguageMode", g_Config.languageMode);

        WriteInt(L"Visual", L"ReticleStyle", g_Config.reticleStyle);
        WriteFloat(L"Visual", L"ReticleScale", g_Config.reticleScale);
        WriteInt(L"Visual", L"HDVectorFontCache", g_Config.hdVectorFontCache ? 1 : 0);

        WriteFloat(L"HUDScale", L"GlobalHudScale", g_Config.globalHudScale);
        WriteFloat(L"HUDScale", L"RadarScale", g_Config.radarScale);
        WriteFloat(L"HUDScale", L"GadgetsAmmoScale", g_Config.gadgetsAmmoScale);
        WriteFloat(L"HUDScale", L"HostilesObjectivesScale", g_Config.hostilesObjectivesScale);
        WriteFloat(L"HUDScale", L"WorldIconsScale", g_Config.worldIconsScale);
        WriteFloat(L"HUDScale", L"MenusTextScale", g_Config.menusTextScale);

        WriteFloat(L"Subtitles", L"SubtitleScale", g_Config.subtitleScale);
        WriteFloat(L"Subtitles", L"SubtitleBottomOffset", g_Config.subtitleBottomOffset);

        WriteInt(L"Controller", L"ControllerIconMode", g_Config.controllerIconMode);

        WriteInt(L"Ultrawide", L"UltrawideEnabled", g_Config.ultrawideEnabled ? 1 : 0);
        WriteInt(L"Ultrawide", L"UltrawideHudMode", g_Config.ultrawideHudMode);
        WriteFloat(L"Ultrawide", L"CustomHudAspect", g_Config.customHudAspect);
        WriteFloat(L"Ultrawide", L"FOVMultiplier", g_Config.fovMultiplier);

        g_Dirty.store(false);
    }

    void MarkDirty()
    {
        g_LastDirtyTime = GetTickCount64();
        g_Dirty.store(true);
    }

    void FlushIfDirty()
    {
        if (g_Dirty.load() && (GetTickCount64() - g_LastDirtyTime) >= 350)
            Save();
    }

    int EffectiveControllerPack()
    {
        if (g_Config.controllerIconMode == 0)
            return Globals::DetectedController.load();
        return ClampI(g_Config.controllerIconMode, 1, 3);
    }
}

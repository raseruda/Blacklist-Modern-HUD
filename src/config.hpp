#pragma once

#include <windows.h>
#include <atomic>
#include <filesystem>
#include <string>

struct ModConfig
{
    // Language (0 = Auto-Detect from game, 1..16 = manual language)
    int languageMode = 0;

    // Visual HD & Reticle
    int reticleStyle = 0;          // 0 = Minimalista (HD), 1 = Cruz Tatica (HD), 2 = Apenas Ponto (HD), 3 = Original (720p)
    float reticleScale = 0.85f;    // 0.25 .. 1.50
    bool hdVectorFontCache = true; // UISystem.ini 4K Scaleform glyph & curve upgrade

    // Granular HUD Scaling
    float globalHudScale = 0.80f;           // 0.50 .. 1.50
    float radarScale = 1.00f;               // 0.50 .. 1.50
    float gadgetsAmmoScale = 1.00f;         // 0.50 .. 1.50
    float hostilesObjectivesScale = 1.00f;  // 0.50 .. 1.50
    float worldIconsScale = 0.90f;          // 0.50 .. 1.50
    float menusTextScale = 1.00f;           // 0.50 .. 1.50

    // Subtitles (Multilingual-safe via DisplayObject transform)
    float subtitleScale = 1.00f;            // 0.50 .. 2.00
    float subtitleBottomOffset = 0.0f;      // -250.0 .. +100.0 px (negative = higher)

    // Controller Icons
    int controllerIconMode = 0;             // 0 = Auto-Detect, 1 = Xbox Series X|S, 2 = PS5 DualSense, 3 = Original

    // Ultrawide & FOV
    bool ultrawideEnabled = true;
    int ultrawideHudMode = 0;               // 0 = 16:9 Centralizado, 1 = 21:9/Nativo Extremidades, 2 = Customizado
    float customHudAspect = 2.388889f;      // 1.333 .. 3.555
    float fovMultiplier = 1.00f;            // 0.75 .. 1.40
};

namespace Globals
{
    inline HMODULE SelfModule = nullptr;
    inline std::filesystem::path ExeDir;
    inline std::filesystem::path AssetsDir;
    inline std::filesystem::path IniPath;

    inline bool IsDX9 = false;
    inline bool FusionFixPresent = false;
    inline HWND GameWindow = nullptr;
    inline std::atomic<bool> MenuOpen{ false };
    inline std::atomic<int> DetectedController{ 1 }; // 1 = XboxSeries, 2 = PS5
    inline std::atomic<int> ScreenWidth{ 1920 };
    inline std::atomic<int> ScreenHeight{ 1080 };
}

namespace Config
{
    ModConfig& Get();
    void ResetDefaults();
    void Load();
    void Save();
    void MarkDirty();
    void FlushIfDirty();

    // Effective controller pack: 1 = XboxSeries, 2 = PS5, 3 = Original
    int EffectiveControllerPack();
}

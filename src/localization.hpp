#pragma once

#include <array>
#include <cstdint>
#include <string>

enum class ModLanguage : int
{
    Auto = 0,
    PT_BR = 1,
    EN = 2,
    DE = 3,
    FR = 4,
    IT = 5,
    ES = 6,
    ZH_TW = 7,
    RU = 8,
    JA = 9,
    PL = 10,
    DA = 11,
    NL = 12,
    NO = 13,
    SV = 14,
    HU = 15,
    CS = 16,
    Count = 17
};

struct UiStrings
{
    const char* windowTitle;
    const char* statusLineFmt; // "API: %s  |  ... %dx%d (%.2f:1)  |  VFS: %s"
    const char* vfsFusionFix;
    const char* vfsMemory;
    const char* autoOptionLabel;

    // 1. Language
    const char* secLanguage;
    const char* lblLanguageMode;
    const char* descLanguageMode;
    const char* lblDetectedLanguage;

    // 2. Ultrawide & FOV
    const char* secUltrawide;
    const char* msgFusionFixActive;
    const char* chkUltrawide;
    const char* descUltrawide;
    const char* lblHudAnchoring;
    const char* descHudAnchoring;
    std::array<const char*, 3> uwModes;
    const char* lblCustomAspect;
    const char* descCustomAspect;
    const char* lblFovMultiplier;
    const char* descFovMultiplier;

    // 3. HD Reticles
    const char* secReticle;
    const char* lblReticleStyle;
    const char* descReticleStyle;
    std::array<const char*, 4> reticleStyles;
    const char* lblReticleScale;
    const char* descReticleScale;

    // 4. Granular HUD Scaling
    const char* secHudScale;
    const char* lblGlobalHudScale;
    const char* descGlobalHudScale;
    const char* lblRadarScale;
    const char* descRadarScale;
    const char* lblGadgetsAmmoScale;
    const char* descGadgetsAmmoScale;
    const char* lblHostilesObjectivesScale;
    const char* descHostilesObjectivesScale;
    const char* lblWorldIconsScale;
    const char* descWorldIconsScale;
    const char* lblMenusTextScale;
    const char* descMenusTextScale;

    // 5. Subtitles & 4K Font Cache
    const char* secSubtitles;
    const char* lblSubtitleScale;
    const char* descSubtitleScale;
    const char* lblSubtitleOffset;
    const char* descSubtitleOffset;
    const char* chkHdVectorFontCache;
    const char* descHdVectorFontCache;

    // 6. Controller Icons
    const char* secController;
    const char* lblControllerMode;
    const char* descControllerMode;
    std::array<const char*, 4> ctrlModes;
    const char* lblDetectedController;
    const char* detectedPlayStation;
    const char* detectedXbox;

    // Footer
    const char* btnReset;
    const char* btnSave;
    const char* hintCloseMenu;
};

namespace Localization
{
    void Init();
    ModLanguage GetDetectedGameLanguage();
    ModLanguage GetEffectiveLanguage();
    const UiStrings& GetStrings();
    const char* GetLanguageDisplayName(ModLanguage lang);
    void BuildLanguageComboItems(const UiStrings& s, std::array<const char*, 17>& outItems);
    std::string CollectAllGlyphs();
}

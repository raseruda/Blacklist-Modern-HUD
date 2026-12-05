#include "hud_scaler.hpp"
#include "config.hpp"
#include "logger.hpp"
#include "pattern.hpp"
#include "ultrawide.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
    struct Point
    {
        float x, y, z;
    };

    struct EngineFString
    {
        char* data = nullptr;
        int32_t count = 0;
        int32_t max = 0;
    };

    enum class HudCategory
    {
        None,
        Reticle,
        Radar,
        GadgetsAmmo,
        HostilesObjectives,
        WorldIcons,
        MenusText,
        DialogSubtitle
    };

    struct TargetTransform
    {
        float scale = 1.0f;
        float offX = 0.0f;
        float offY = 0.0f;
        float pivotX = 0.0f;
        float pivotY = 0.0f;
        bool usePivot = false;
        bool hideClip = false;
        bool forceDotOverride = false;
        bool dotActive = false;
        float dotX = 640.0f;
        float dotY = 360.0f;
        float dotAlpha = 100.0f;
        uintptr_t ownerScene = 0;

        bool NearlyEqual(const TargetTransform& o) const
        {
            return std::abs(scale - o.scale) < 0.001f &&
                   std::abs(offX - o.offX) < 0.02f &&
                   std::abs(offY - o.offY) < 0.02f &&
                   std::abs(pivotX - o.pivotX) < 0.02f &&
                   std::abs(pivotY - o.pivotY) < 0.02f &&
                   usePivot == o.usePivot &&
                   hideClip == o.hideClip &&
                   forceDotOverride == o.forceDotOverride &&
                   dotActive == o.dotActive &&
                   std::abs(dotX - o.dotX) < 0.02f &&
                   std::abs(dotY - o.dotY) < 0.02f &&
                   std::abs(dotAlpha - o.dotAlpha) < 0.1f;
        }
    };

    struct CachedScene
    {
        uintptr_t scene = 0;
        uintptr_t root = 0;
        std::unordered_map<std::string, uintptr_t> children;
        uint32_t framesSeen = 0;
        bool seen = false;
        bool edgeAAApplied = false;
    };

    struct TrackedSubtitle
    {
        uintptr_t scene = 0;
        uintptr_t clip = 0;
        bool edgeAAApplied = false;
    };

    std::mutex g_TargetMutex;
    std::unordered_map<uintptr_t, TargetTransform> g_Targets;
    std::unordered_map<uintptr_t, CachedScene> g_SceneCache;
    std::unordered_map<uintptr_t, int> g_ClipColors;
    std::vector<TrackedSubtitle> g_TrackedSubtitles;
    HudScaler::LiveReticleState g_LiveReticle{};
    HudScaler::LiveReticleState g_TickReticle{};
    ULONGLONG g_LastReticleTickMs = 0;
    bool g_LastCovered = false;

    using ReticleSetColorFn = void(__fastcall*)(uintptr_t, void*, int);
    ReticleSetColorFn g_OrigReticleSetColor = nullptr;

    void __fastcall Hook_ReticleSetColor(uintptr_t widget, void* edx, int colorState)
    {
        if (widget)
        {
            uintptr_t clipObj = *reinterpret_cast<const uintptr_t*>(widget);
            if (clipObj)
            {
                std::lock_guard lock(g_TargetMutex);
                g_ClipColors[clipObj] = colorState;
            }
        }
        if (g_OrigReticleSetColor)
            g_OrigReticleSetColor(widget, edx, colorState);
    }

    using GlyphCacheConfigureFn = uint8_t(__fastcall*)(void*, void*, const uint32_t*);
    GlyphCacheConfigureFn g_OrigGlyphCacheConfigure = nullptr;

    uint8_t __fastcall Hook_GlyphCacheConfigure(void* self, void* edx, const uint32_t* params)
    {
        if (reinterpret_cast<uintptr_t>(params) <= 0x10000u)
            return 1;
        uint32_t local[14];
        std::memcpy(local, params, sizeof(local));
        if (Config::Get().hdVectorFontCache)
        {
            local[0] = 2048; // TexWidth
            local[1] = 2048; // TexHeight
            local[2] = 4;    // NumTextures (4x 2048x2048 A8 -> smooth 256-level subpixel AA in all 14 languages)
            local[3] = 192;  // MaxSlotHeight
            local[4] = 2;    // SlotPadding
            local[5] = 2048; // TexUpdWidth
            local[6] = 2048; // TexUpdHeight
            float maxRasterScale = 4.0f;
            std::memcpy(&local[7], &maxRasterScale, sizeof(float)); // MaxRasterScale = 4.0f (native 1:1 up to 4K)
            local[8] = 2048; // MaxVectorCacheSize (for giant >192px headings)
        }
        return g_OrigGlyphCacheConfigure ? g_OrigGlyphCacheConfigure(self, edx, local) : 1;
    }

    void* g_SetRoot = nullptr;
    uintptr_t(__thiscall* g_GetViewport)(uintptr_t) = nullptr;
    void* (__thiscall* g_FStringCtor)(EngineFString*, const char*) = nullptr;
    void(__thiscall* g_FStringDtor)(EngineFString*) = nullptr;
    using SceneGetChildFn = uintptr_t(__fastcall*)(uintptr_t scene, void* edx, const EngineFString* childName);
    SceneGetChildFn g_OrigSceneGetChild = nullptr;
    uintptr_t g_SceneGetChildAddr = 0;
    bool g_Dx9 = false;
    bool g_FlushHooked = false;

    __declspec(noinline) bool SafeReadFStringDirect(const EngineFString* fs, char* outBuf, int outCap)
    {
        __try
        {
            if (reinterpret_cast<uintptr_t>(fs) <= 0x10000u ||
                reinterpret_cast<uintptr_t>(fs->data) <= 0x10000u ||
                !outBuf || outCap < 2)
                return false;

            if (fs->count >= 2 && fs->count <= outCap)
            {
                const char* s = fs->data;
                if (s[fs->count - 1] != '\0')
                    return false;
                int n = fs->count - 1;
                for (int i = 0; i < n; ++i)
                    outBuf[i] = s[i];
                outBuf[n] = '\0';
                return n > 0;
            }
            if (fs->count <= -2 && fs->count >= -outCap)
            {
                const auto* ws = reinterpret_cast<const wchar_t*>(fs->data);
                int wlen = -fs->count;
                if (ws[wlen - 1] != L'\0')
                    return false;
                int n = wlen - 1;
                for (int i = 0; i < n; ++i)
                {
                    wchar_t wc = ws[i];
                    outBuf[i] = (wc > 0 && wc <= 0x7F) ? static_cast<char>(wc) : '?';
                }
                outBuf[n] = '\0';
                return n > 0;
            }
            return false;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    uintptr_t __fastcall Hook_SceneGetChild(uintptr_t scene, void* edx, const EngineFString* childName)
    {
        uintptr_t clip = g_OrigSceneGetChild ? g_OrigSceneGetChild(scene, edx, childName) : 0;
        if (clip && scene && childName)
        {
            char nameBuf[128]{};
            if (SafeReadFStringDirect(childName, nameBuf, sizeof(nameBuf)) &&
                _stricmp(nameBuf, "SubtitleText") == 0)
            {
                std::lock_guard lock(g_TargetMutex);
                bool exists = std::any_of(g_TrackedSubtitles.begin(), g_TrackedSubtitles.end(),
                    [clip](const TrackedSubtitle& s) { return s.clip == clip; });
                if (!exists)
                {
                    g_TrackedSubtitles.push_back({ scene, clip, false });
                    Logger::Log("HudScaler: Tracked SubtitleText scene=0x%08X clip=0x%08X",
                                static_cast<unsigned int>(scene), static_cast<unsigned int>(clip));
                }
            }
        }
        return clip;
    }

    void __cdecl Hook_HudReticlesTick(Mem::Regs& regs)
    {
        if (!regs.ebp)
            return;
        const uint8_t visible   = *reinterpret_cast<const uint8_t*>(regs.ebp - 0x36);
        const uint8_t inReach   = *reinterpret_cast<const uint8_t*>(regs.ebp - 0x35);
        const int     color     = *reinterpret_cast<const int*>(regs.ebp - 0x3C);
        const float   stageX    = *reinterpret_cast<const float*>(regs.ebp - 0x48);
        const float   stageY    = *reinterpret_cast<const float*>(regs.ebp - 0x44);

        HudScaler::LiveReticleState st{};
        st.visible    = (visible != 0) && std::isfinite(stageX) && std::isfinite(stageY);
        st.stageX     = st.visible ? stageX : 640.0f;
        st.stageY     = st.visible ? stageY : 360.0f;
        st.alpha      = (inReach != 0) ? 100.0f : 72.0f;
        st.colorState = (color >= 0 && color <= 2) ? color : 1;

        std::lock_guard lock(g_TargetMutex);
        g_TickReticle       = st;
        g_LastReticleTickMs = GetTickCount64();
    }

    __declspec(noinline) void SafeEnableEdgeAA(uintptr_t movie)
    {
        __try
        {
            if (movie <= 0x10000u)
                return;
            uintptr_t* vt = *reinterpret_cast<uintptr_t**>(movie);
            if (reinterpret_cast<uintptr_t>(vt) <= 0x10000u)
                return;
            auto setEdgeAA = reinterpret_cast<void(__thiscall*)(uintptr_t, int)>(vt[0x50 / 4]);
            if (reinterpret_cast<uintptr_t>(setEdgeAA) > 0x10000u)
                setEdgeAA(movie, 4); // EdgeAA_On = 4
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    struct CullRoot
    {
        uintptr_t node;
        float x, y;
    };
    std::mutex g_CullMutex;
    std::vector<CullRoot> g_CullRoots, g_NextCullRoots;

    void __cdecl Hook_CullRect(Mem::Regs& regs)
    {
        if (!(regs.eax & 0xFF))
            return;
        const auto drawn = *reinterpret_cast<const uintptr_t*>(regs.ebx + 8);
        auto* out = reinterpret_cast<float*>(regs.ebp - 0x20);
        std::lock_guard lock(g_CullMutex);
        for (const auto& r : g_CullRoots)
        {
            if (r.node != drawn)
                continue;
            out[0] -= r.x;
            out[1] -= r.y;
            out[2] += r.x;
            out[3] += r.y;
            break;
        }
    }

    // Intercepts GFx::Value::SetDisplayInfo inside FlushToScaleform BEFORE Scaleform commits DisplayInfo.
    // regs.esi = UI::DisplayObject*, regs.edx = GFx::Value::DisplayInfo*
    // Never mutates obj+0x00..0x18 in memory -> zero frame-to-frame drift!
    void __cdecl Hook_FlushDisplayInfo(Mem::Regs& regs)
    {
        if (!regs.esi || !regs.edx)
            return;

        TargetTransform t{};
        {
            std::lock_guard lock(g_TargetMutex);
            auto it = g_Targets.find(regs.esi);
            if (it == g_Targets.end())
                return;
            t = it->second;
        }

        const float natSX = *reinterpret_cast<const float*>(regs.esi + 0x00);
        const float natSY = *reinterpret_cast<const float*>(regs.esi + 0x04);
        const float natX  = *reinterpret_cast<const float*>(regs.esi + 0x10);
        const float natY  = *reinterpret_cast<const float*>(regs.esi + 0x14);
        if (!std::isfinite(natSX) || !std::isfinite(natSY) ||
            !std::isfinite(natX) || !std::isfinite(natY))
            return;

        static int s_FlushLogCount = 0;
        if (s_FlushLogCount < 8)
        {
            ++s_FlushLogCount;
            Logger::Log("HudScaler: FlushDisplayInfo[%d] obj=0x%08X scale=%.2f off=(%.1f,%.1f) dot=%d",
                        s_FlushLogCount, static_cast<unsigned int>(regs.esi),
                        t.scale, t.offX, t.offY, t.forceDotOverride ? 1 : 0);
        }

        auto* di = reinterpret_cast<uint8_t*>(regs.edx);
        double&   diX      = *reinterpret_cast<double*>(di + 0x00);
        double&   diY      = *reinterpret_cast<double*>(di + 0x08);
        double&   diXScale = *reinterpret_cast<double*>(di + 0x18);
        double&   diYScale = *reinterpret_cast<double*>(di + 0x20);
        double&   diAlpha  = *reinterpret_cast<double*>(di + 0x28);
        bool&     diVis    = *reinterpret_cast<bool*>(di + 0x30);
        uint16_t& vars     = *reinterpret_cast<uint16_t*>(di + 0xD4);

        const double baseSX = (natSX > 0.01f) ? static_cast<double>(natSX) : 100.0;
        const double baseSY = (natSY > 0.01f) ? static_cast<double>(natSY) : 100.0;

        if (t.hideClip)
        {
            diVis = false;
            vars |= 0x40u;
            return;
        }

        if (t.forceDotOverride)
        {
            if (t.dotActive)
            {
                diX      = static_cast<double>(t.dotX);
                diY      = static_cast<double>(t.dotY);
                diXScale = 100.0 * t.scale;
                diYScale = 100.0 * t.scale;
                diAlpha  = static_cast<double>(t.dotAlpha);
                diVis    = true;
                vars |= (0x01u | 0x02u | 0x08u | 0x10u | 0x20u | 0x40u);
            }
            else
            {
                diXScale = baseSX * t.scale;
                diYScale = baseSY * t.scale;
                diVis    = (*reinterpret_cast<const uint8_t*>(regs.esi + 0x40) != 0);
                vars |= (0x08u | 0x10u | 0x40u);
            }
            return;
        }

        const double pivX = t.usePivot ? (static_cast<double>(t.pivotX) - natX) * (1.0 - t.scale) : 0.0;
        const double pivY = t.usePivot ? (static_cast<double>(t.pivotY) - natY) * (1.0 - t.scale) : 0.0;

        diX      = static_cast<double>(natX) + t.offX + pivX;
        diY      = static_cast<double>(natY) + t.offY + pivY;
        diXScale = baseSX * t.scale;
        diYScale = baseSY * t.scale;
        diVis    = (*reinterpret_cast<const uint8_t*>(regs.esi + 0x40) != 0);
        vars |= (0x01u | 0x02u | 0x08u | 0x10u | 0x40u);
    }

    __declspec(noinline) void SetRootDx9(uintptr_t obj, const Point* pos)
    {
        const auto method = g_SetRoot;
        __asm
        {
            mov esi, obj
            mov ecx, pos
            call method
        }
    }

    void CallSetRoot(uintptr_t obj, const Point& pos)
    {
        if (!g_SetRoot || !obj)
            return;
        if (g_Dx9)
            SetRootDx9(obj, &pos);
        else
            reinterpret_cast<void(__thiscall*)(uintptr_t, const Point*)>(g_SetRoot)(obj, &pos);
    }

    void MarkObjectDirty(uintptr_t obj, bool includeAlphaVis)
    {
        if (!obj || !*reinterpret_cast<const uintptr_t*>(obj + 0x5C))
            return;
        Point orig = *reinterpret_cast<const Point*>(obj + 0x10);
        if (!std::isfinite(orig.x) || !std::isfinite(orig.y) || !std::isfinite(orig.z))
            return;
        // Nudge obj+0x10 temporarily so SetRoot registers `obj` in the engine DirtyList while restoring exact `orig`
        *reinterpret_cast<float*>(obj + 0x10) = orig.x + 1.0f;
        CallSetRoot(obj, orig);
        uint32_t mask = 0x01u | 0x02u | 0x08u | 0x10u;
        if (includeAlphaVis)
            mask |= 0x40u | 0x400u;
        *reinterpret_cast<uint32_t*>(obj + 0x4C) |= mask;
    }

    __declspec(noinline) bool SafeReadFString(uintptr_t scene, ptrdiff_t off, char* outBuf, int outCap)
    {
        __try
        {
            if (scene <= 0x10000u || !outBuf || outCap < 2)
                return false;
            const auto* fs = *reinterpret_cast<const EngineFString* const*>(scene + off);
            if (reinterpret_cast<uintptr_t>(fs) <= 0x10000u || reinterpret_cast<uintptr_t>(fs->data) <= 0x10000u)
                return false;

            if (fs->count >= 2 && fs->count <= outCap)
            {
                const char* s = fs->data;
                if (s[fs->count - 1] != '\0')
                    return false;
                int n = fs->count - 1;
                for (int i = 0; i < n; ++i)
                    outBuf[i] = s[i];
                outBuf[n] = '\0';
                return n > 0;
            }
            if (fs->count <= -2 && fs->count >= -outCap)
            {
                const auto* ws = reinterpret_cast<const wchar_t*>(fs->data);
                int wlen = -fs->count;
                if (ws[wlen - 1] != L'\0')
                    return false;
                int n = wlen - 1;
                for (int i = 0; i < n; ++i)
                {
                    wchar_t wc = ws[i];
                    outBuf[i] = (wc > 0 && wc <= 0x7F) ? static_cast<char>(wc) : '?';
                }
                outBuf[n] = '\0';
                return n > 0;
            }
            return false;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    __declspec(noinline) uintptr_t SafeReadPtr(uintptr_t base, ptrdiff_t off)
    {
        __try
        {
            if (base <= 0x10000u)
                return 0;
            uintptr_t val = *reinterpret_cast<const uintptr_t*>(base + off);
            return (val > 0x10000u) ? val : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
    }

    __declspec(noinline) bool SafeReadReticleWidget(uintptr_t widget, uintptr_t& outDispObj, int& outColor)
    {
        __try
        {
            if (widget <= 0x10000u)
                return false;
            uintptr_t clip = *reinterpret_cast<const uintptr_t*>(widget);
            if (clip <= 0x10000u)
                return false;
            uintptr_t dispObj = *reinterpret_cast<const uintptr_t*>(clip + 0x1A8);
            if (dispObj <= 0x10000u || *reinterpret_cast<const uintptr_t*>(dispObj + 0x5C) <= 0x10000u)
                return false;
            outDispObj = dispObj;
            outColor   = *reinterpret_cast<const int*>(widget + 0x10);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    __declspec(noinline) bool SafeReadClipState(uintptr_t clip, uint8_t& vis, float& alp, float& wx, float& wy)
    {
        __try
        {
            if (clip <= 0x10000u)
                return false;
            vis = *reinterpret_cast<const uint8_t*>(clip + 0x40);
            alp = *reinterpret_cast<const float*>(clip + 0x38);
            wx  = *reinterpret_cast<const float*>(clip + 0x10);
            wy  = *reinterpret_cast<const float*>(clip + 0x14);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool ExtractSceneName(uintptr_t scene, std::string& outClean, std::string& outRaw)
    {
        static constexpr ptrdiff_t kOffsets[] = { 0x1AC, 0x1A4 };
        char buf[260]{};
        for (ptrdiff_t off : kOffsets)
        {
            if (!SafeReadFString(scene, off, buf, 255))
                continue;

            outRaw = buf;
            std::string clean = outRaw;
            auto slash = clean.find_last_of("\\/");
            if (slash != std::string::npos)
                clean = clean.substr(slash + 1);
            if (clean.size() > 4)
            {
                const char* ext = clean.c_str() + clean.size() - 4;
                if (_stricmp(ext, ".gfx") == 0 || _stricmp(ext, ".swf") == 0)
                    clean.resize(clean.size() - 4);
            }
            if (!clean.empty())
            {
                outClean = std::move(clean);
                return true;
            }
        }
        return false;
    }

    bool SceneIs(const char* clean, std::initializer_list<const char*> names)
    {
        for (const char* candidate : names)
        {
            if (_stricmp(clean, candidate) == 0)
                return true;
        }
        return false;
    }

    float ComputeScale(HudCategory cat)
    {
        const auto& cfg = Config::Get();
        switch (cat)
        {
        case HudCategory::Reticle:            return cfg.reticleScale;
        case HudCategory::Radar:              return cfg.globalHudScale * cfg.radarScale;
        case HudCategory::GadgetsAmmo:        return cfg.globalHudScale * cfg.gadgetsAmmoScale;
        case HudCategory::HostilesObjectives: return cfg.globalHudScale * cfg.hostilesObjectivesScale;
        case HudCategory::WorldIcons:         return cfg.globalHudScale * cfg.worldIconsScale;
        case HudCategory::MenusText:          return cfg.menusTextScale;
        case HudCategory::DialogSubtitle:     return cfg.subtitleScale;
        default:                              return 1.0f;
        }
    }

    Point ComputeUltrawideOffset(int anchorX, int anchorY, bool covered)
    {
        const auto& cfg = Config::Get();
        if (covered || !cfg.ultrawideEnabled || Globals::FusionFixPresent)
            return { 0.0f, 0.0f, 0.0f };

        float aspect = Ultrawide::GetAspectRatio();
        if (!std::isfinite(aspect) || aspect <= 0.0f)
            return { 0.0f, 0.0f, 0.0f };

        constexpr float ref = 16.0f / 9.0f;
        float constraint = 0.0f;
        if (cfg.ultrawideHudMode == 0)
            constraint = ref; // 16:9 centered
        else if (cfg.ultrawideHudMode == 2)
            constraint = std::clamp(cfg.customHudAspect, 4.0f / 3.0f, 32.0f / 9.0f);

        float scale = std::min(1.0f, aspect / ref);
        float nativeW = ref * scale;
        float safeW = (constraint > 0.0f) ? std::min(aspect, constraint) : aspect;
        float offX = anchorX * (safeW - nativeW) * 0.5f * 1280.0f / nativeW;
        float offY = anchorY * (1.0f - scale) * 360.0f / scale;
        return { offX, offY, 0.0f };
    }

    void RegisterTarget(uintptr_t obj, const TargetTransform& target, std::vector<std::pair<uintptr_t, bool>>& dirtyQueue,
                        const char* sceneName = nullptr, const char* childName = nullptr)
    {
        if (!obj || !*reinterpret_cast<const uintptr_t*>(obj + 0x5C))
            return;

        const bool incAlphaVis = target.forceDotOverride || target.hideClip;
        std::lock_guard lock(g_TargetMutex);
        auto [it, inserted] = g_Targets.emplace(obj, target);
        if (inserted)
        {
            static int s_RegLogCount = 0;
            if (s_RegLogCount < 24)
            {
                ++s_RegLogCount;
                Logger::Log("HudScaler: Target[%d] %s/%s obj=0x%08X scale=%.2f off=(%.1f,%.1f) hide=%d",
                            s_RegLogCount,
                            sceneName ? sceneName : "?",
                            childName ? childName : "root",
                            static_cast<unsigned int>(obj),
                            target.scale, target.offX, target.offY,
                            target.hideClip ? 1 : 0);
            }
            dirtyQueue.emplace_back(obj, incAlphaVis);
        }
        else if (!it->second.NearlyEqual(target))
        {
            it->second = target;
            dirtyQueue.emplace_back(obj, incAlphaVis);
        }
        else
        {
            it->second.ownerScene = target.ownerScene;
        }
    }

    void ProcessScene(uintptr_t scene, bool covered, std::vector<std::pair<uintptr_t, bool>>& dirtyQueue,
                      HudScaler::LiveReticleState& nextRet)
    {
        std::string cleanName, rawName;
        if (!ExtractSceneName(scene, cleanName, rawName))
            return;
        const char* name = cleanName.c_str();

        const auto& cfg = Config::Get();

        // Expand Scaleform tree cull rect so moved/scaled HUD & subtitles are never clipped
        {
            const auto holder = SafeReadPtr(scene, 400);
            const auto movie  = SafeReadPtr(holder, 0);
            const auto node   = SafeReadPtr(movie, 68);
            if (node)
            {
                const float aspect = Ultrawide::GetAspectRatio();
                float cx = std::max(0.0f, 360.0f * aspect - 640.0f) + 320.0f;
                float cy = std::max(0.0f, 640.0f / aspect - 360.0f) + 320.0f;
                std::lock_guard lock(g_CullMutex);
                if (!std::any_of(g_NextCullRoots.begin(), g_NextCullRoots.end(), [node](const CullRoot& e) { return e.node == node; }))
                    g_NextCullRoots.push_back({ node, cx, cy });
            }

            const auto root = SafeReadPtr(scene, 0x1A8);
            auto& cache = g_SceneCache[scene];
            if (cache.scene != scene || cache.root != root)
            {
                cache.scene = scene;
                cache.root  = root;
                cache.children.clear();
                cache.framesSeen    = 0;
                cache.edgeAAApplied = false;

                static std::unordered_set<std::string> s_LoggedScenes;
                if (s_LoggedScenes.size() < 32 && s_LoggedScenes.insert(cleanName).second)
                {
                    Logger::Log("HudScaler: SeenScene[%zu] raw='%s' clean='%s'",
                                s_LoggedScenes.size(), rawName.c_str(), cleanName.c_str());
                }
            }
            if (movie && cfg.hdVectorFontCache && !cache.edgeAAApplied)
            {
                SafeEnableEdgeAA(movie);
                cache.edgeAAApplied = true;
            }
            cache.seen = true;
            ++cache.framesSeen;
        }

        const auto root = SafeReadPtr(scene, 0x1A8);

        // 1. Subtitles: SceneSystem ("System" / "SceneSystem") exposes SubtitleText directly at scene + 0x298
        if (SceneIs(name, { "System", "SceneSystem" }))
        {
            uintptr_t subText = SafeReadPtr(scene, 0x298);
            if (subText)
            {
                TargetTransform t{};
                t.scale      = cfg.subtitleScale;
                t.offY       = cfg.subtitleBottomOffset;
                t.pivotX     = 640.0f;
                t.pivotY     = 630.0f;
                t.usePivot   = true;
                t.ownerScene = scene;
                RegisterTarget(subText, t, dirtyQueue, name, "SubtitleText");
            }
            return;
        }

        // 2. Reticles ("HudReticles" / "HUD_Reticles") via native ReticleWidget slots at scene + 0x2A4 + k*4
        if (SceneIs(name, { "HudReticles", "HUD_Reticles" }))
        {
            const bool customVectorMode = (cfg.reticleStyle >= 0 && cfg.reticleStyle <= 2);

            for (int k = 0; k < 12; ++k)
            {
                uintptr_t widget = SafeReadPtr(scene, 0x2A4 + k * 4);
                uintptr_t wObj = 0;
                int wColor = 1;
                if (!SafeReadReticleWidget(widget, wObj, wColor))
                    continue;

                if (customVectorMode && !covered && !nextRet.visible)
                {
                    uint8_t vis = 0;
                    float alp = 0.0f, wx = 0.0f, wy = 0.0f;
                    if (SafeReadClipState(wObj, vis, alp, wx, wy) && vis != 0 && std::isfinite(alp) && alp > 1.0f)
                    {
                        if (std::isfinite(wx) && std::isfinite(wy))
                        {
                            nextRet.visible = true;
                            nextRet.stageX  = wx;
                            nextRet.stageY  = wy;
                            nextRet.alpha   = std::clamp(alp, 0.0f, 100.0f);
                            int color = (wColor >= 0 && wColor <= 2) ? wColor : 1;
                            {
                                std::lock_guard lock(g_TargetMutex);
                                uintptr_t wClip = SafeReadPtr(widget, 0);
                                auto itCol = g_ClipColors.find(wClip ? wClip : wObj);
                                if (itCol != g_ClipColors.end() && itCol->second >= 0 && itCol->second <= 2)
                                    color = itCol->second;
                            }
                            nextRet.colorState = color;
                        }
                    }
                }
                TargetTransform wt{};
                wt.scale      = cfg.reticleScale;
                wt.hideClip   = customVectorMode;
                wt.ownerScene = scene;
                RegisterTarget(wObj, wt, dirtyQueue, name, "weapon_widget");
            }

            if (uintptr_t dotClip = SafeReadPtr(scene, 0x2DC))
            {
                if (uintptr_t dotObj = SafeReadPtr(dotClip, 0x1A8))
                {
                    TargetTransform dt{};
                    dt.scale      = cfg.reticleScale;
                    dt.hideClip   = customVectorMode;
                    dt.ownerScene = scene;
                    RegisterTarget(dotObj, dt, dirtyQueue, name, "dot");
                }
            }
            return;
        }

        if (!root)
            return;

        // 3. Radar
        if (SceneIs(name, { "HudRadar", "HUD_Radar", "HudMPRadar" }))
        {
            Point uw = ComputeUltrawideOffset(-1, 1, covered);
            TargetTransform t{ ComputeScale(HudCategory::Radar), uw.x, uw.y, 125.3f, 611.6f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudMPBMSRadar" }))
        {
            Point uw = ComputeUltrawideOffset(0, 1, covered);
            TargetTransform t{ ComputeScale(HudCategory::Radar), uw.x, uw.y, 640.0f, 640.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }

        // 4. Weapons, Gadgets & Mark and Execute (share bottom-right corner anchor so they never overlap)
        if (SceneIs(name, { "HudWeapon", "HUD_Weapon" }) ||
            SceneIs(name, { "HudMarkAndExecute", "HUD_Mark_And_Execute" }))
        {
            Point uw = ComputeUltrawideOffset(1, 1, covered);
            TargetTransform t{ ComputeScale(HudCategory::GadgetsAmmo), uw.x, uw.y, 1185.0f, 650.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudGadgets", "HUD_Gadgets" }))
        {
            Point uw = ComputeUltrawideOffset(-1, 1, covered);
            TargetTransform t{ ComputeScale(HudCategory::GadgetsAmmo), uw.x, uw.y, 120.0f, 650.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudSelectionWheel", "HUD_SelectionWheel" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::GadgetsAmmo), 0.0f, 0.0f, 640.0f, 360.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudAdvWeapon", "HudAdvWeapon_MERC", "ADV_Weapon", "ADV_Weapon_MERC" }))
        {
            Point uw = ComputeUltrawideOffset(1, 1, covered);
            TargetTransform t{ ComputeScale(HudCategory::GadgetsAmmo), uw.x, uw.y, 1185.0f, 650.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudAdvGadgets", "HudAdvGadgets_MERC", "ADV_Gadgets", "ADV_Gadgets_MERC",
                            "HudAdvGadgetsClassic", "HudAdvGadgetsClassic_MERC", "HudMPHealth", "HUD_MP_Health" }))
        {
            Point uw = ComputeUltrawideOffset(-1, 1, covered);
            TargetTransform t{ ComputeScale(HudCategory::GadgetsAmmo), uw.x, uw.y, 110.0f, 650.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }

        // 5. Objectives & Scoreboards (never touch 3D world-space HudObjectives / HudObjectivesADV beacons)
        if (SceneIs(name, { "MissionObjectives", "HUD_MissionObjectives", "Mission_Objectives" }))
        {
            Point uwTop = ComputeUltrawideOffset(-1, -1, covered);
            TargetTransform t{ ComputeScale(HudCategory::HostilesObjectives), uwTop.x, uwTop.y, 80.0f, 70.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudObjectiveProgress", "ADV_ObjectiveProgress", "HudMPFrontlineProgress",
                            "ADV_ObjectiveProgress_Frontline", "WaveRecap" }) ||
            _strnicmp(name, "HudMPScoreBar", 13) == 0)
        {
            Point uw = ComputeUltrawideOffset(0, -1, covered);
            TargetTransform t{ ComputeScale(HudCategory::HostilesObjectives), uw.x, uw.y, 640.0f, 55.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }

        // 6. 3D World Interaction Icons (GeoInteractive / Cover2Cover stay at their exact 3D projected coords!)
        if (SceneIs(name, { "GeoInteractive", "SC6GeoInteractive", "Cover2Cover",
                            "HudCoopRevive", "Hud_CoopRevive_v2", "HudCoopRevive_SS" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::WorldIcons), 0.0f, 0.0f, 0.0f, 0.0f, false };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudDetection", "HUD_Detection", "HudTips", "HUD_Tips", "HudTips_ADV", "ADV_HUD_Tips" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::WorldIcons), 0.0f, 0.0f, 640.0f, 360.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }

        // 7. Notifications, Menus & Dialogs
        if (SceneIs(name, { "HudTutorial", "HUD_Tutorial" }))
        {
            Point uwLeft = ComputeUltrawideOffset(-1, 0, covered);
            TargetTransform t{ ComputeScale(HudCategory::MenusText), uwLeft.x, uwLeft.y, 80.0f, 360.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudMPMessage", "HudMPActionReward" }))
        {
            Point uw = ComputeUltrawideOffset(0, -1, covered);
            TargetTransform t{ ComputeScale(HudCategory::MenusText), uw.x, uw.y, 640.0f, 120.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "SMIControlRibbon" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::MenusText), 0.0f, 0.0f, 640.0f, 42.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "MessageBox", "Loading", "PauseSP", "MenuStart", "SMIShadownet" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::MenusText), 0.0f, 0.0f, 640.0f, 360.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "DialogSystem" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::DialogSubtitle), 0.0f, cfg.subtitleBottomOffset, 640.0f, 610.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
            return;
        }
        if (SceneIs(name, { "HudMPReticleAddons", "Interrogation" }))
        {
            TargetTransform t{ ComputeScale(HudCategory::Reticle), 0.0f, 0.0f, 640.0f, 360.0f, true };
            t.ownerScene = scene;
            RegisterTarget(root, t, dirtyQueue, name);
        }
    }
}

namespace HudScaler
{
    void Update(uintptr_t manager, bool covered)
    {
        g_LastCovered = covered;
        if (!g_SetRoot || !g_FlushHooked || !manager)
            return;

        {
            std::lock_guard lock(g_CullMutex);
            g_NextCullRoots.clear();
        }
        for (auto& [k, c] : g_SceneCache)
            c.seen = false;

        std::vector<std::pair<uintptr_t, bool>> dirtyQueue;
        HudScaler::LiveReticleState nextRet{};
        const auto slots = *reinterpret_cast<const uintptr_t*>(manager + 0x120);
        const auto count = *reinterpret_cast<const int*>(manager + 0x124);
        if (slots && count >= 0 && count <= 1024)
        {
            for (int i = 0; i < count; ++i)
            {
                const auto slot = slots + i * 12;
                // Slots with index <= -2 are empty/deleted FMap tombstone buckets whose slot+8 is freed memory
                if (*reinterpret_cast<const int*>(slot) <= -2)
                    continue;
                const auto scenes = *reinterpret_cast<const uintptr_t*>(slot + 8);
                const auto data   = scenes ? *reinterpret_cast<const uintptr_t* const*>(scenes) : nullptr;
                const auto size   = scenes ? *reinterpret_cast<const int*>(scenes + 4) : 0;
                if (!data || size < 0 || size > 512)
                    continue;
                for (int j = 0; j < size; ++j)
                {
                    if (data[j])
                        ProcessScene(data[j], covered, dirtyQueue, nextRet);
                }
            }
        }

        // Process standalone/permanent SubtitleText scenes captured via UI::Scene::GetChild
        std::unordered_set<uintptr_t> activeSubtitleScenes;
        {
            std::vector<TrackedSubtitle> subsCopy;
            {
                std::lock_guard lock(g_TargetMutex);
                subsCopy = g_TrackedSubtitles;
            }

            const auto& cfg = Config::Get();
            std::vector<uintptr_t> deadClips;
            for (auto& entry : subsCopy)
            {
                uintptr_t dispObj = SafeReadPtr(entry.clip, 0x1A8);
                if (!dispObj || !SafeReadPtr(dispObj, 0x5C))
                {
                    deadClips.push_back(entry.clip);
                    continue;
                }

                activeSubtitleScenes.insert(entry.scene);

                const auto holder = SafeReadPtr(entry.scene, 400);
                const auto movie  = SafeReadPtr(holder, 0);
                const auto node   = SafeReadPtr(movie, 68);
                if (node)
                {
                    const float aspect = Ultrawide::GetAspectRatio();
                    float cx = std::max(0.0f, 360.0f * aspect - 640.0f) + 320.0f;
                    float cy = std::max(0.0f, 640.0f / aspect - 360.0f) + 320.0f;
                    std::lock_guard lock(g_CullMutex);
                    if (!std::any_of(g_NextCullRoots.begin(), g_NextCullRoots.end(), [node](const CullRoot& e) { return e.node == node; }))
                        g_NextCullRoots.push_back({ node, cx, cy });
                }
                if (movie && cfg.hdVectorFontCache && !entry.edgeAAApplied)
                {
                    SafeEnableEdgeAA(movie);
                    entry.edgeAAApplied = true;
                    std::lock_guard lock(g_TargetMutex);
                    for (auto& ts : g_TrackedSubtitles)
                    {
                        if (ts.clip == entry.clip)
                            ts.edgeAAApplied = true;
                    }
                }

                TargetTransform t{};
                t.scale      = cfg.subtitleScale;
                t.offX       = 0.0f;
                t.offY       = cfg.subtitleBottomOffset;
                t.pivotX     = 640.0f;
                t.pivotY     = 630.0f;
                t.usePivot   = true;
                t.ownerScene = entry.scene;
                RegisterTarget(dispObj, t, dirtyQueue, "System", "SubtitleText");
            }

            if (!deadClips.empty())
            {
                std::lock_guard lock(g_TargetMutex);
                std::erase_if(g_TrackedSubtitles, [&deadClips](const TrackedSubtitle& s) {
                    return std::find(deadClips.begin(), deadClips.end(), s.clip) != deadClips.end();
                });
            }
        }

        {
            std::lock_guard lock(g_TargetMutex);
            g_LiveReticle = nextRet;
        }

        // Prune unloaded scenes & their DisplayObjects (preserve active SubtitleText owner scenes)
        std::unordered_set<uintptr_t> deadScenes;
        for (auto it = g_SceneCache.begin(); it != g_SceneCache.end();)
        {
            if (!it->second.seen && activeSubtitleScenes.count(it->first) == 0)
            {
                deadScenes.insert(it->first);
                it = g_SceneCache.erase(it);
            }
            else
            {
                ++it;
            }
        }
        if (!deadScenes.empty())
        {
            std::lock_guard lock(g_TargetMutex);
            std::erase_if(g_Targets, [&deadScenes](const auto& kv) {
                if (deadScenes.count(kv.second.ownerScene) != 0)
                {
                    g_ClipColors.erase(kv.first);
                    return true;
                }
                return false;
            });
        }

        {
            std::lock_guard lock(g_CullMutex);
            g_CullRoots.swap(g_NextCullRoots);
        }

        for (const auto& [obj, incAlphaVis] : dirtyQueue)
            MarkObjectDirty(obj, incAlphaVis);
    }

    LiveReticleState GetLiveReticleState()
    {
        std::lock_guard lock(g_TargetMutex);
        if (g_LastCovered)
            return LiveReticleState{};
        if (GetTickCount64() - g_LastReticleTickMs <= 120 && g_TickReticle.visible)
            return g_TickReticle;
        return g_LiveReticle;
    }

    bool IsActivelyAiming()
    {
        std::lock_guard lock(g_TargetMutex);
        return !g_LastCovered &&
               (GetTickCount64() - g_LastReticleTickMs <= 120) &&
               g_TickReticle.visible;
    }

    void Init()
    {
        auto pCull = Mem::FindPattern("8B CF D9 5D EC E8 ? ? ? ? 83 3F 00 88 45 FF 0F 84");
        auto pVp   = Mem::FindPattern("55 8B EC 83 EC 10 89 4D F0 C7 45 FC 00 00 00 00 8B 45 F0 83 B8 5C 02 00 00 00 74 3D");
        auto pDx11 = Mem::FindPattern("55 8B EC 51 56 8B F1 83 7E 5C 00 0F 84 ? ? ? ? 8B 4D 08 F3 0F 10 01 F3 0F 10 56 10");
        auto pDx9  = Mem::FindPattern("55 8B EC 83 EC 08 83 7E 5C 00 0F 84 ? ? ? ? F3 0F 10 01 F3 0F 10 56 10");

        g_Dx9         = (pDx9 != 0);
        g_SetRoot     = reinterpret_cast<void*>(g_Dx9 ? pDx9 : pDx11);
        g_GetViewport = reinterpret_cast<decltype(g_GetViewport)>(pVp);
        Logger::LogHook("HudScaler.SetRoot", reinterpret_cast<uintptr_t>(g_SetRoot));
        Logger::LogHook("HudScaler.CullRect", pCull);

        if (pCull && !Globals::FusionFixPresent)
            Mem::CreateMidHook(pCull + 10, 6, Hook_CullRect); // 83 3F 00 (3B) + 88 45 FF (3B) = 6B

        // Resolve and hook UI::Scene::GetChild to capture SubtitleText dynamically
        if (auto pChildBlk = Mem::FindPattern("8D 4D E4 E8 ? ? ? ? 33 FF 89 7D FC 8B 4E 40 8D 45 E4 50 E8 ? ? ? ? 89 46 44"))
        {
            g_FStringCtor       = reinterpret_cast<decltype(g_FStringCtor)>(Mem::GetBranchTarget(pChildBlk + 3));
            g_SceneGetChildAddr = Mem::GetBranchTarget(pChildBlk + 20);
        }
        if (auto pDtor = Mem::FindPattern("C7 45 FC FF FF FF FF 8D 4D E8 E8 ? ? ? ? 8B 8E 4C 01 00 00", 10))
            g_FStringDtor = reinterpret_cast<decltype(g_FStringDtor)>(Mem::GetBranchTarget(pDtor));

        Logger::LogHook("HudScaler.GetChild", g_SceneGetChildAddr);
        if (g_SceneGetChildAddr)
            Mem::HookFunction(g_SceneGetChildAddr, &Hook_SceneGetChild, g_OrigSceneGetChild);

        // Hook FlushToScaleform right before SetDisplayInfo (52 51 8B 08 E8 rel32 = 9 bytes)
        if (auto pFlush11 = Mem::FindPattern("8B 46 5C 8B 48 08 8D 95 10 FF FF FF 52 51 8B 08 E8"))
        {
            g_FlushHooked = Mem::CreateMidHook(pFlush11 + 12, 9, Hook_FlushDisplayInfo);
            Logger::LogHook("HudScaler.FlushInfo11", pFlush11 + 12);
        }
        else if (auto pFlush9 = Mem::FindPattern("8B 46 5C 8B 48 08 8D 54 24 10 52 51 8B 08 E8"))
        {
            g_FlushHooked = Mem::CreateMidHook(pFlush9 + 10, 9, Hook_FlushDisplayInfo);
            Logger::LogHook("HudScaler.FlushInfo9", pFlush9 + 10);
        }
        else
        {
            Logger::LogHook("HudScaler.FlushInfo", 0);
        }

        // Raise Scaleform glyph cache TexUpdWidth/TexUpdHeight (256x512 -> 1024x1024) for sharp HD subtitles
        auto [codeStart, codeSize] = Mem::GetCodeSection();
        int patchedGlyph = 0;
        for (auto site : Mem::FindPatterns(codeStart, codeSize, "C7 45 8C 00 01 00 00 C7 45 90 00 02 00 00", 4))
        {
            Mem::Write<uint32_t>(site + 3, 1024);
            Mem::Write<uint32_t>(site + 10, 1024);
            ++patchedGlyph;
        }
        for (auto site : Mem::FindPatterns(codeStart, codeSize, "C7 85 54 FF FF FF 00 01 00 00 C7 85 58 FF FF FF 00 02 00 00", 4))
        {
            Mem::Write<uint32_t>(site + 6, 1024);
            Mem::Write<uint32_t>(site + 16, 1024);
            ++patchedGlyph;
        }
        Logger::Log("HudScaler: Patched %d Scaleform TexUpd glyph limits to 1024x1024", patchedGlyph);

        // Hook Scaleform::Render::GlyphCache::Configure for 4K subpixel anti-aliased glyph rasterization
        auto pGlyphCfg = Mem::FindPattern("55 8B EC 53 56 8B 75 08 57 8B D9 6A 0E 8D 7B 04 59 F3 A5");
        Logger::LogHook("HudScaler.GlyphCacheConfig", pGlyphCfg);
        if (pGlyphCfg)
            Mem::HookFunction(pGlyphCfg, &Hook_GlyphCacheConfigure, g_OrigGlyphCacheConfigure);

        // Hook ReticleWidget::SetColor to capture real-time enemy/neutral/friendly color state
        auto pRetColor = Mem::FindPattern("55 8B EC 83 EC 1C 89 4D F8 8B 45 F8 8B 48 10 3B 4D 08 0F 84");
        Logger::LogHook("HudScaler.ReticleSetColor", pRetColor);
        if (pRetColor)
            Mem::HookFunction(pRetColor, &Hook_ReticleSetColor, g_OrigReticleSetColor);

        // Hook HudReticles::Tick right before ReticleWidget::SetColor (7 bytes: 8B 55 C4 52 8B 4D CC)
        auto pRetTick = Mem::FindPattern("8B 55 C4 52 8B 4D CC E8");
        Logger::LogHook("HudScaler.HudReticlesTick", pRetTick);
        if (pRetTick)
            Mem::CreateMidHook(pRetTick, 7, Hook_HudReticlesTick);
    }
}

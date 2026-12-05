#include "ultrawide.hpp"
#include "config.hpp"
#include "hud_scaler.hpp"
#include "logger.hpp"
#include "pattern.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <d3d9.h>
#include <mutex>

namespace
{
    constexpr float kDefaultAspect = 16.0f / 9.0f;
    constexpr float kRadians = 3.14159265358979323846f / 180.0f;

    int* g_ResWidthPtr  = nullptr;
    int* g_ResHeightPtr = nullptr;

    // -----------------------------------------------------------------------
    // Camera Hor+ FOV & User Multiplier (from Camera.ixx / CameraFrame.ixx)
    // -----------------------------------------------------------------------
    struct CameraContext
    {
        uintptr_t viewport = 0;
        uintptr_t controller = 0;
        ULONGLONG updated = 0;
        bool gameplay = false;
        bool cinematic = false;
        float originalTarget = 0.0f;
    };

    std::array<CameraContext, 8> g_CamContexts;
    std::mutex g_CamMutex;
    uintptr_t(__cdecl* g_GetEngine)() = nullptr;
    uintptr_t(__thiscall* g_GetActorCamera)(uintptr_t) = nullptr;

    using SceneOneFn        = uintptr_t(__fastcall*)(uintptr_t, void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, float);
    using SceneTwoFn        = uintptr_t(__fastcall*)(uintptr_t, void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, float, float);
    using SceneTwoNearFarFn = uintptr_t(__fastcall*)(uintptr_t, void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, float, float, float, float);
    using SceneOneNearFarFn = uintptr_t(__fastcall*)(uintptr_t, void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, float, float, float);

    SceneOneFn        g_OrigSceneOne = nullptr;
    SceneTwoFn        g_OrigSceneTwo = nullptr;
    SceneTwoNearFarFn g_OrigSceneTwoNF = nullptr;
    SceneOneNearFarFn g_OrigSceneOneNF = nullptr;

    float* (__cdecl* g_GetLeadResource)() = nullptr;
    using TriggerCullBiasFn = void(__cdecl*)(char);
    TriggerCullBiasFn g_OrigTriggerCullBias = nullptr;
    float g_FOVDiff = 1.0f;

    bool IsGameplayCam(int kind, int mode)
    {
        static constexpr int kLocomotion[] = {
            2, 5, 6, 10, 13, 19, 20, 23, 24, 27, 30, 31,
            32, 33, 36, 49, 57, 64, 68, 90, 92, 93, 94, 95,
            118, 122, 127, 132, 137, 142, 147, 152, 157, 162, 167, 172,
            177, 182, 187, 188, 194, 207, 208, 317, 320, 323, 329, 332
        };
        return kind == 2 && std::find(std::begin(kLocomotion), std::end(kLocomotion), mode) != std::end(kLocomotion);
    }

    bool IsCinematicCam(int kind, int mode)
    {
        return kind == 8 || (kind == 2 && (mode == 248 || mode == 249 || mode == 250));
    }

    bool ValidAngle(float angle, float aspect)
    {
        return std::isfinite(angle) && angle > 0.0f && angle < 180.0f && std::isfinite(aspect) && aspect > 0.0f;
    }

    float HorizontalFOV(float angle, float aspect)
    {
        return ValidAngle(angle, aspect)
            ? 2.0f * std::atan(std::tan(angle * kRadians * 0.5f) * aspect / kDefaultAspect) / kRadians
            : angle;
    }

    uintptr_t FindViewport(uintptr_t controller, uintptr_t wanted = 0, uintptr_t cameraActor = 0)
    {
        const auto engine = g_GetEngine ? g_GetEngine() : 0;
        const auto client = engine ? *reinterpret_cast<const uintptr_t*>(engine + 0x44) : 0;
        const auto count  = client ? *reinterpret_cast<const int32_t*>(client + 0x30) : 0;
        const auto views  = client ? *reinterpret_cast<const uintptr_t* const*>(client + 0x2C) : nullptr;
        if ((!controller && !cameraActor) || !views || count <= 0 || count > 8)
            return 0;
        const auto split = *reinterpret_cast<const uintptr_t*>(engine + 0x25C);
        for (int32_t i = 0; i < count; ++i)
        {
            const auto vp = views[i];
            if (!vp || (wanted && wanted != vp) || (i != 0 && vp != split))
                continue;
            const auto actor = *reinterpret_cast<const uintptr_t*>(vp + 0x30);
            if (cameraActor)
            {
                if (actor && g_GetActorCamera && (*reinterpret_cast<const uint32_t*>(actor + 0x60) & (1u << 18)) && g_GetActorCamera(actor) == cameraActor)
                    return vp;
            }
            else if (actor == controller)
                return vp;
        }
        return 0;
    }

    float ViewportAspect(uintptr_t vp)
    {
        const auto w = *reinterpret_cast<const int32_t*>(vp + 0x4A0);
        const auto h = *reinterpret_cast<const int32_t*>(vp + 0x4A4);
        return (w > 0 && h > 0) ? (static_cast<float>(w) / static_cast<float>(h)) : Ultrawide::GetAspectRatio();
    }

    void __cdecl Hook_CameraTarget(Mem::Regs& regs)
    {
        const auto camera = regs.esi;
        const auto owner  = *reinterpret_cast<const uintptr_t*>(camera + 0x1C);
        const auto vp     = FindViewport(0, 0, owner);
        const auto ctrl   = vp ? *reinterpret_cast<const uintptr_t*>(vp + 0x30) : 0;
        const auto entity = *reinterpret_cast<const uintptr_t*>(camera + 0x2C);
        const int kind    = entity ? *reinterpret_cast<const int*>(entity + 8) : -1;
        const int mode    = entity ? *reinterpret_cast<const int*>(entity + 12) : -1;
        const bool cine   = IsCinematicCam(kind, mode) || (ctrl && (*reinterpret_cast<const uint32_t*>(ctrl + 0x3A4) & 4));
        const bool game   = !cine && IsGameplayCam(kind, mode);

        auto& angle = *reinterpret_cast<float*>(regs.ebp - 4);
        const float origTarget = angle;
        if (!vp || !entity)
            return;

        {
            std::lock_guard lock(g_CamMutex);
            auto sel = std::find_if(g_CamContexts.begin(), g_CamContexts.end(), [&](const CameraContext& c) { return c.viewport == vp; });
            if (sel == g_CamContexts.end())
                sel = std::min_element(g_CamContexts.begin(), g_CamContexts.end(), [](const auto& a, const auto& b) { return a.updated < b.updated; });
            *sel = { vp, ctrl, GetTickCount64(), game, cine, origTarget };
        }
    }

    void __cdecl Hook_TriggerScreenCullBias(char)
    {
        if (!g_GetLeadResource)
            return;
        auto* lead = reinterpret_cast<float**>(g_GetLeadResource());
        if (!lead || !lead[2])
            return;
        lead[2][130] = 0.0001f / std::max(1.0f, g_FOVDiff);
    }

    float ForwardAngle(uintptr_t vp, float angle, bool updateCull)
    {
        if (!vp || !Config::Get().ultrawideEnabled)
            return angle;
        const auto ctrl = *reinterpret_cast<const uintptr_t*>(vp + 0x30);
        if (!FindViewport(ctrl, vp))
            return angle;

        const float aspect = ViewportAspect(vp);
        const bool nativeCorr = *reinterpret_cast<const int32_t*>(vp + 0x520) != 0;

        CameraContext ctx{};
        {
            std::lock_guard lock(g_CamMutex);
            for (const auto& c : g_CamContexts)
            {
                if (c.viewport == vp && c.controller == ctrl && c.updated)
                {
                    ctx = c;
                    break;
                }
            }
        }

        float result = angle;
        if (ValidAngle(angle, aspect))
        {
            // Apply user FOV multiplier uniformly across all gameplay stances/transitions (crouch, stand, cover, ADS)
            // in tangent space right before Hor+ aspect projection so native camera interpolation stays rock-solid.
            float mult = std::clamp(Config::Get().fovMultiplier, 0.75f, 1.40f);
            float baseAngle = angle;
            if (!ctx.cinematic && std::abs(mult - 1.0f) > 0.001f)
            {
                float maxVert = 2.0f * std::atan(std::tan(75.0f * kRadians) * kDefaultAspect / aspect) / kRadians;
                float scaled  = 2.0f * std::atan(std::tan(baseAngle * kRadians * 0.5f) * mult) / kRadians;
                baseAngle     = std::clamp(scaled, 1.0f, std::max(1.0f, maxVert));
            }

            const bool nativeWide = nativeCorr && aspect > kDefaultAspect;
            if (!nativeWide)
            {
                float h = HorizontalFOV(baseAngle, aspect);
                if (!ctx.cinematic)
                    h = std::min(h, 150.0f);
                result = h;
            }
            else if (!ctx.cinematic)
            {
                float h = HorizontalFOV(baseAngle, aspect);
                if (h > 150.0f)
                    result = 2.0f * std::atan(std::tan(150.0f * kRadians * 0.5f) * kDefaultAspect / aspect) / kRadians;
                else
                    result = baseAngle;
            }
            else
            {
                result = baseAngle;
            }
        }

        if (updateCull && ValidAngle(angle, aspect))
        {
            float horiz = (nativeCorr && aspect > kDefaultAspect) ? HorizontalFOV(result, aspect) : result;
            float ref   = ValidAngle(ctx.originalTarget, aspect) ? ctx.originalTarget : angle;
            g_FOVDiff   = std::max(1.0f, horiz / ref);
            Hook_TriggerScreenCullBias(0);
        }
        return result;
    }

    uintptr_t __fastcall Hook_SceneOne(uintptr_t s, void* edx, uintptr_t vp, uintptr_t a, uintptr_t p, uintptr_t r, float ang)
    {
        return g_OrigSceneOne(s, edx, vp, a, p, r, ForwardAngle(vp, ang, true));
    }

    uintptr_t __fastcall Hook_SceneTwo(uintptr_t s, void* edx, uintptr_t vp, uintptr_t a, uintptr_t p, uintptr_t r, float ang, float sec)
    {
        return g_OrigSceneTwo(s, edx, vp, a, p, r, ForwardAngle(vp, ang, true), ForwardAngle(vp, sec, false));
    }

    uintptr_t __fastcall Hook_SceneTwoNF(uintptr_t s, void* edx, uintptr_t vp, uintptr_t a, uintptr_t p, uintptr_t r, float ang, float sec, float n, float f)
    {
        return g_OrigSceneTwoNF(s, edx, vp, a, p, r, ForwardAngle(vp, ang, true), ForwardAngle(vp, sec, false), n, f);
    }

    uintptr_t __fastcall Hook_SceneOneNF(uintptr_t s, void* edx, uintptr_t vp, uintptr_t a, uintptr_t p, uintptr_t r, float ang, float n, float f)
    {
        return g_OrigSceneOneNF(s, edx, vp, a, p, r, ForwardAngle(vp, ang, true), n, f);
    }

    // -----------------------------------------------------------------------
    // Ultrawide HUD Projection, Letterbox, Reticle, and Mouse Hooks
    // -----------------------------------------------------------------------
    bool g_Pillarbox = false;
    bool g_HUDClipped = false;
    bool g_HUDBuffer = false;
    bool g_DX9Matrices = false;
    const float* g_ReticlePos = nullptr;

    bool IsWide()   { return Config::Get().ultrawideEnabled && Ultrawide::GetAspectRatio() > kDefaultAspect + 0.01f; }
    bool IsNarrow() { return Config::Get().ultrawideEnabled && Ultrawide::GetAspectRatio() < kDefaultAspect - 0.01f; }
    // Keep full Ultrawide viewport active even on Pause/SMI menus (never force 16:9 black pillarbox bars)
    bool ClipUI()   { return false; }
    bool ScaleUI()  { return (IsWide() || IsNarrow()); }

    using LetterboxFn = BOOL(__fastcall*)(uintptr_t, void*, int*, int*, int*, int*);
    LetterboxFn g_OrigLetterbox = nullptr;

    BOOL __fastcall Hook_Letterbox(uintptr_t device, void* edx, int* x, int* y, int* w, int* h)
    {
        BOOL ret = g_OrigLetterbox(device, edx, x, y, w, h);
        if (!Config::Get().ultrawideEnabled)
            return ret;
        int sw = *reinterpret_cast<int*>(device + 180);
        int sh = *reinterpret_cast<int*>(device + 184);
        *x = 0;
        *y = 0;
        *w = sw;
        *h = sh;
        return FALSE;
    }

    using ReticlePosFn = float* (__fastcall*)(uintptr_t, void*, float*);
    ReticlePosFn g_OrigReticlePos = nullptr;

    float* __fastcall Hook_ReticlePos(uintptr_t cam, void* edx, float* out)
    {
        float* res = g_OrigReticlePos(cam, edx, out);
        g_ReticlePos = res;
        return res;
    }

    using IsSplitscreenFn = bool(__cdecl*)();
    IsSplitscreenFn g_IsSplitscreen = nullptr;

    using Viewport2MovieFn = float* (__fastcall*)(uintptr_t, void*, float*, const float*, uintptr_t);
    Viewport2MovieFn g_OrigViewport2Movie = nullptr;

    float* __fastcall Hook_Viewport2Movie(uintptr_t scene, void* edx, float* out, const float* pos, uintptr_t vp)
    {
        float* res = g_OrigViewport2Movie(scene, edx, out, pos, vp);
        if (pos != std::exchange(g_ReticlePos, nullptr) || (g_IsSplitscreen && g_IsSplitscreen()))
            return res;
        if (IsWide())
        {
            float mw = 720.0f * Ultrawide::GetAspectRatio();
            out[0] = out[0] * mw / 1280.0f - (mw - 1280.0f) * 0.5f;
        }
        else if (IsNarrow())
        {
            float mh = 1280.0f / Ultrawide::GetAspectRatio();
            out[1] = out[1] * mh / 720.0f - (mh - 720.0f) * 0.5f;
        }
        return res;
    }

    bool IsStageOverlay(uintptr_t frame, uintptr_t batch, const float* m)
    {
        auto* vertices = *reinterpret_cast<uint8_t**>(frame + 0xC);
        int stride = *reinterpret_cast<int*>(frame + 0x10);
        int count  = *reinterpret_cast<int*>(batch + 20);
        if (!vertices || count < 4 || count > 8)
            return false;
        float minX = FLT_MAX, maxX = -FLT_MAX, minY = FLT_MAX, maxY = -FLT_MAX;
        for (int i = 0; i < count; ++i)
        {
            const uint8_t* v = vertices + i * stride;
            float x = (stride <= 12) ? static_cast<float>(*reinterpret_cast<const int16_t*>(v)) : *reinterpret_cast<const float*>(v);
            float y = (stride <= 12) ? static_cast<float>(*reinterpret_cast<const int16_t*>(v + 2)) : *reinterpret_cast<const float*>(v + 4);
            float cx = m[0] * x + m[1] * y + m[3];
            float cy = m[4] * x + m[5] * y + m[7];
            minX = std::min(minX, cx); maxX = std::max(maxX, cx);
            minY = std::min(minY, cy); maxY = std::max(maxY, cy);
        }
        return minY <= -0.99f && maxY >= 0.99f && minX <= -0.99f && maxX >= 0.99f;
    }

    void ScaleMatrixRow(float* m)
    {
        float aspect = Ultrawide::GetAspectRatio();
        if (IsWide())
        {
            float s = kDefaultAspect / aspect;
            for (int i = 0; i < 4; ++i) m[i] *= s;
        }
        else if (IsNarrow())
        {
            float s = aspect / kDefaultAspect;
            for (int i = 4; i < 8; ++i) m[i] *= s;
        }
    }

    void ScaleHUDViewport(uint32_t& x, uint32_t& y, uint32_t& w, uint32_t& h)
    {
        g_HUDClipped = ClipUI();
        if (!g_HUDClipped)
            return;
        float aspect = Ultrawide::GetAspectRatio();
        if (IsWide())
        {
            float nw = static_cast<float>(h) * kDefaultAspect;
            x = static_cast<uint32_t>((static_cast<float>(w) - nw) * 0.5f);
            w = static_cast<uint32_t>(nw);
        }
        else
        {
            float nh = static_cast<float>(w) / kDefaultAspect;
            y = static_cast<uint32_t>((static_cast<float>(h) - nh) * 0.5f);
            h = static_cast<uint32_t>(nh);
        }
    }

    void __cdecl Hook_CanvasViewport(Mem::Regs& regs)
    {
        float aspect = Ultrawide::GetAspectRatio();
        double val = (Config::Get().ultrawideEnabled && aspect > kDefaultAspect)
            ? (2.0 / (static_cast<double>(aspect) / kDefaultAspect))
            : 2.0;
        std::memcpy(regs.xmm[1], &val, sizeof(double));
    }

    void __cdecl Hook_ScreenFade(Mem::Regs& regs)
    {
        float aspect = Ultrawide::GetAspectRatio();
        float val = (Config::Get().ultrawideEnabled && aspect > kDefaultAspect)
            ? (kDefaultAspect / aspect)
            : 1.0f;
        std::memcpy(regs.xmm[1], &val, sizeof(float));
    }

    void __cdecl Hook_RenderHUD_DX11(Mem::Regs& regs)
    {
        auto& x = *reinterpret_cast<uint32_t*>(regs.ebp - 0xAC);
        ScaleHUDViewport(x, regs.edx, regs.ecx, regs.eax);
    }

    void __cdecl Hook_RenderHUD_DX9(Mem::Regs& regs)
    {
        auto& x = *reinterpret_cast<uint32_t*>(regs.ebp - 0xB4);
        ScaleHUDViewport(x, regs.ecx, regs.eax, regs.edx);
    }

    void __cdecl Hook_CoveringScene(Mem::Regs& regs)
    {
        g_Pillarbox = (regs.ebx & 0xFF) != 0 || Ultrawide::IsMenuCursor();
        HudScaler::Update(regs.esi, g_Pillarbox);
    }

    void __cdecl Hook_CoveringScene_ChainOnly(Mem::Regs& regs)
    {
        bool covered = (regs.ebx & 0xFF) != 0 || Ultrawide::IsMenuCursor();
        HudScaler::Update(regs.esi, covered);
    }

    void __cdecl Hook_HUDPrimitiveMatrix(Mem::Regs& regs)
    {
        if (ScaleUI())
            ScaleMatrixRow(reinterpret_cast<float*>(regs.ebp - 0x84));
    }

    void __cdecl Hook_RenderUIBuffer(Mem::Regs& regs)
    {
        g_HUDBuffer = (*reinterpret_cast<int*>(regs.esp + 4) == 11);
    }

    bool IsHUDBatch(uintptr_t ebx, uint8_t* matrices, uint32_t size)
    {
        auto batch = *reinterpret_cast<uintptr_t*>(ebx + 8);
        if (!g_HUDBuffer || !ScaleUI() || *reinterpret_cast<uintptr_t*>(batch + 36))
            return false;
        return !(size == 128 && IsStageOverlay(ebx, batch, reinterpret_cast<float*>(matrices)));
    }

    void __cdecl Hook_UIBatchMatrices_DX11(Mem::Regs& regs)
    {
        auto* data = *reinterpret_cast<uint8_t**>(regs.esp);
        auto size  = *reinterpret_cast<uint32_t*>(regs.esp + 8);
        if (!IsHUDBatch(regs.ebx, data, size))
            return;
        for (uint32_t off = 0; off < size; off += 128)
            ScaleMatrixRow(reinterpret_cast<float*>(data + off));
    }

    void __cdecl Hook_UIBatchMatrices_DX9(Mem::Regs& regs)
    {
        static std::vector<uint8_t> s_Matrices;
        auto batch = *reinterpret_cast<uintptr_t*>(regs.ebx + 8);
        auto size  = *reinterpret_cast<uint32_t*>(batch + 0x1C) * 128;
        auto* data = reinterpret_cast<uint8_t*>(regs.edi);
        if (!IsHUDBatch(regs.ebx, data, size))
            return;
        s_Matrices.assign(data, data + size);
        for (uint32_t off = 0; off < size; off += 128)
            ScaleMatrixRow(reinterpret_cast<float*>(s_Matrices.data() + off));
        regs.edi = reinterpret_cast<uintptr_t>(s_Matrices.data());
    }

    int g_SidesSaved = 0, g_TopSaved = 0;
    bool g_BarsDX9 = false;
    void __cdecl Hook_Bars(Mem::Regs& regs)
    {
        ptrdiff_t sidesOff = g_BarsDX9 ? 0xB4 : 0xAC;
        ptrdiff_t topOff   = g_BarsDX9 ? 0xAC : 0xC0;
        auto& sidesW = *reinterpret_cast<int*>(regs.ebp - sidesOff);
        auto& topH   = *reinterpret_cast<int*>(regs.ebp - topOff);
        g_SidesSaved = sidesW;
        g_TopSaved   = topH;
        if (!g_Pillarbox || (!IsWide() && !IsNarrow()))
            return;
        float w = static_cast<float>(g_BarsDX9 ? regs.ebx : regs.edi);
        float h = static_cast<float>(g_BarsDX9 ? regs.edi : regs.esi);
        if (IsWide())
            sidesW = std::max(sidesW, static_cast<int>((w - h * kDefaultAspect) * 0.5f));
        else
            topH   = std::max(topH, static_cast<int>((h - w / kDefaultAspect) * 0.5f));
        *reinterpret_cast<uint8_t*>(regs.ebp - 0xA1) = 1;
    }

    void __cdecl Hook_BarsDone(Mem::Regs& regs)
    {
        ptrdiff_t sidesOff = g_BarsDX9 ? 0xB4 : 0xAC;
        ptrdiff_t topOff   = g_BarsDX9 ? 0xAC : 0xC0;
        *reinterpret_cast<int*>(regs.ebp - sidesOff) = g_SidesSaved;
        *reinterpret_cast<int*>(regs.ebp - topOff)   = g_TopSaved;
    }

    void __cdecl Hook_UIAlignment(Mem::Regs& regs)
    {
        // Always complete the replaced `movss dword ptr [eax+4], xmm0` instruction first
        *reinterpret_cast<float*>(regs.eax + 4) = *reinterpret_cast<const float*>(regs.xmm[0]);
        if (!Config::Get().ultrawideEnabled)
            return;
        int wi = *reinterpret_cast<int*>(regs.ebp - 8);
        int hi = *reinterpret_cast<int*>(regs.ebp - 4);
        if (wi <= 0 || hi <= 0)
        {
            wi = *reinterpret_cast<const int*>(regs.esi + 0x4A0);
            hi = static_cast<int>(regs.ebx);
        }
        float w = static_cast<float>(wi);
        float h = static_cast<float>(hi);
        if (w <= 0.0f || h <= 0.0f)
            return;
        float x = *reinterpret_cast<float*>(regs.esi + 0x3C);
        float y = *reinterpret_cast<float*>(regs.esi + 0x40);
        float aspect = w / h;
        float mw = 1280.0f, mh = 720.0f;
        if (aspect > kDefaultAspect)
            mw = 720.0f * aspect;
        else
            mh = 1280.0f / aspect;
        *reinterpret_cast<float*>(regs.eax + 0) = x * mw / w - (mw - 1280.0f) * 0.5f;
        *reinterpret_cast<float*>(regs.eax + 4) = y * mh / h - (mh - 720.0f) * 0.5f;
    }

    const float* g_PauseAspectDX9 = nullptr;
    void __cdecl Hook_PauseAspect(Mem::Regs& regs)
    {
        float fallback = g_PauseAspectDX9 ? *g_PauseAspectDX9 : *reinterpret_cast<const float*>(regs.esi + 0x50);
        float val = (Config::Get().ultrawideEnabled && Ultrawide::GetAspectRatio() > kDefaultAspect)
            ? Ultrawide::GetAspectRatio()
            : fallback;
        std::memcpy(regs.xmm[0], &val, sizeof(float));
    }

    // -----------------------------------------------------------------------
    // Bink Video Resize Fix, Boot/Fullscreen Movie Aspect, & ValidateResolution
    // -----------------------------------------------------------------------
    using CreateVideoTexturesFn = char(__cdecl*)(uintptr_t, char);
    CreateVideoTexturesFn g_OrigCreateVideoTextures = nullptr;

    char __cdecl Hook_CreateVideoTextures(uintptr_t device, char keepBuffers)
    {
        static int s_BufW = 0, s_BufH = 0;
        auto& w = *reinterpret_cast<int*>(device + 8576);
        auto& h = *reinterpret_cast<int*>(device + 8580);
        if (!keepBuffers || !s_BufW)
        {
            s_BufW = w;
            s_BufH = h;
            return g_OrigCreateVideoTextures(device, keepBuffers);
        }
        int origW = w, origH = h;
        w = s_BufW;
        h = s_BufH;
        char res = g_OrigCreateVideoTextures(device, keepBuffers);
        w = origW;
        h = origH;
        return res;
    }

    using ValidateResFn = void(__fastcall*)(uintptr_t, void*, uintptr_t, int*, int*, int*, unsigned int*, int*, int*, int*, int*);
    ValidateResFn g_OrigValidateRes = nullptr;

    void __fastcall Hook_ValidateResolution(uintptr_t dev, void* edx, uintptr_t vp, int* w, int* h,
                                            int* mode, unsigned int* ref, int* fmt, int* depth, int* samp, int* asp)
    {
        int reqW = *w, reqH = *h;
        bool windowed = (*mode == 0 && reqW > 0 && reqH > 0);
        g_OrigValidateRes(dev, edx, vp, w, h, mode, ref, fmt, depth, samp, asp);
        if (windowed && *mode == 0)
        {
            *w = reqW;
            *h = reqH;
        }
    }

    using BootMovieFn = int(__cdecl*)(uintptr_t, uintptr_t, float, float, int, int, float, float, int, int, float, int);
    BootMovieFn g_OrigBootMovie = nullptr;

    int __cdecl Hook_BootMovie(uintptr_t dev, uintptr_t tex, float w, float h, int vw, int vh,
                               float left, float top, int sx, int sy, float op, int blend)
    {
        if (Config::Get().ultrawideEnabled && std::isfinite(w) && std::isfinite(h) && w > 0 && h > 0 &&
            vw > 0 && vh > 0 && vw <= 16384 && vh <= 16384)
        {
            RECT rc{};
            bool hasWnd = Globals::GameWindow && GetClientRect(Globals::GameWindow, &rc) && rc.right > 0 && rc.bottom > 0;
            float cw = hasWnd ? static_cast<float>(rc.right) : w;
            float ch = hasWnd ? static_cast<float>(rc.bottom) : h;
            float sc = std::min(cw / vw, ch / vh);
            left = w * (1.0f - (vw * sc / cw)) * 0.5f;
            top  = h * (1.0f - (vh * sc / ch)) * 0.5f;
        }
        return g_OrigBootMovie(dev, tex, w, h, vw, vh, left, top, sx, sy, op, blend);
    }

    std::atomic<bool> g_ClearMovie{ false };
    void(__fastcall* g_MovieClearDX11)(uintptr_t, void*, uint32_t, void*, uint32_t, uint32_t, float, uint32_t) = nullptr;

    void __cdecl Hook_FullScreenMovieRect(Mem::Regs& regs)
    {
        if (!Config::Get().ultrawideEnabled || *reinterpret_cast<const uint8_t*>(regs.esi + 0x100) == 0)
            return;
        auto renderer = *reinterpret_cast<const uintptr_t*>(regs.esi + 0xBC);
        if (!renderer)
            return;
        int vw = *reinterpret_cast<const int*>(renderer + 0x30);
        int vh = *reinterpret_cast<const int*>(renderer + 0x34);
        if (vw <= 0 || vh <= 0)
            return;
        float aspect = g_HUDClipped ? kDefaultAspect : Ultrawide::GetAspectRatio();
        float sc = std::min(aspect / static_cast<float>(vw), 1.0f / static_cast<float>(vh));
        float sx = static_cast<float>(vw) * sc / aspect;
        float sy = static_cast<float>(vh) * sc;
        auto* quad = reinterpret_cast<float*>(regs.ebp - 0x60);
        for (int i = 0; i < 4; ++i)
            quad[i] *= (i % 2 == 0) ? sx : sy;
        g_ClearMovie.store(sx < 0.9999f || sy < 0.9999f);
    }

    void __cdecl Hook_ClearMovieDX11(Mem::Regs& regs)
    {
        if (g_ClearMovie.exchange(false) && g_MovieClearDX11)
            g_MovieClearDX11(regs.esi, nullptr, 0, nullptr, 1, 0xFF000000, 1.0f, 0);
    }

    void __cdecl Hook_ClearMovieDX9(Mem::Regs& regs)
    {
        if (g_ClearMovie.exchange(false))
        {
            auto* dev = *reinterpret_cast<IDirect3DDevice9**>(regs.esi + 0x34);
            if (dev)
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        }
    }
}

namespace Ultrawide
{
    // Captured in InputHook via UWindowsViewport input tick
    extern uintptr_t g_GameViewport;

    bool IsMenuCursor()
    {
        if (!g_GameViewport)
            return true;
        auto field = [](ptrdiff_t off) { return *reinterpret_cast<int*>(g_GameViewport + off); };
        return field(0x510) != 0 || field(0x514) != 0 || field(0x518) != 0;
    }

    float GetAspectRatio()
    {
        int w = g_ResWidthPtr ? *g_ResWidthPtr : 0;
        int h = g_ResHeightPtr ? *g_ResHeightPtr : 0;
        if (w <= 0 || h <= 0)
        {
            w = Globals::ScreenWidth.load();
            h = Globals::ScreenHeight.load();
        }
        return (w > 0 && h > 0) ? (static_cast<float>(w) / static_cast<float>(h)) : kDefaultAspect;
    }

    void Init()
    {
        if (auto pRes11 = Mem::FindPattern("A3 ? ? ? ? 8B 8E ? ? ? ? 89 0D ? ? ? ? 85 DB 74 13 83 BE"))
        {
            g_ResWidthPtr  = *reinterpret_cast<int**>(pRes11 + 1);
            g_ResHeightPtr = *reinterpret_cast<int**>(pRes11 + 13);
        }
        else if (auto pRes9 = Mem::FindPattern("89 0D ? ? ? ? 8B 96 ? ? ? ? 89 15 ? ? ? ? 85 DB 74 13"))
        {
            g_ResWidthPtr  = *reinterpret_cast<int**>(pRes9 + 2);
            g_ResHeightPtr = *reinterpret_cast<int**>(pRes9 + 14);
        }

        // Always hook CoveringScene for live HudScaler updates
        // Bytes at pCov: 84 DB (test bl,bl, 2B) + 0F 84 xx xx xx xx (jz rel32, 6B) = 8B (relocated by CreateMidHook)
        if (auto pCov = Mem::FindPattern("84 DB 0F 84 ? ? ? ? 8D 86 20 01 00 00"))
        {
            if (Globals::FusionFixPresent)
            {
                // Hook right before CoveringScene (at `84 DB` -> wait, if FusionFix hooked pCov, hook `pCov - 5`?
                // No, if FusionFix is present, hook at `8D 86 20 01 00 00` or skip if covered=0; better: hook pCov+8 for covered, or let's check)
                Mem::CreateMidHook(pCov + 8, 6, Hook_CoveringScene_ChainOnly);
            }
            else
            {
                Mem::CreateMidHook(pCov, 8, Hook_CoveringScene);
            }
        }

        if (Globals::FusionFixPresent)
            return;

        // 1. Canvas & RenderDevice letterbox removal
        if (auto pCanvas = Mem::FindPattern("F2 0F 10 0D ? ? ? ? F2 0F 10 15 ? ? ? ? 89 47 10"))
        {
            Mem::MakeNOP(pCanvas, 8);
            Mem::CreateMidHook(pCanvas, 8, Hook_CanvasViewport);
        }
        if (auto pJbe = Mem::FindPattern("76 23 8B 06"))
            Mem::Write<uint8_t>(pJbe, 0xEB);
        if (auto pLb = Mem::FindPattern("55 8B EC 83 EC 08 8B 81 B4 00 00 00 53 56 8B 75 10 89 06 8B 91 B8 00 00 00 8D 99 B4 00 00 00"))
            Mem::HookFunction(pLb, &Hook_Letterbox, g_OrigLetterbox);

        // 2. RenderHUD viewport clip & Scaleform matrices
        if (auto pHud11 = Mem::FindPattern("F3 0F 11 04 24 50 8B 85 ? ? ? ? 51 52 50 57"))
        {
            Mem::CreateMidHook(pHud11, 5, Hook_RenderHUD_DX11);
        }
        else if (auto pHud9 = Mem::FindPattern("F3 0F 11 04 24 52 8B 95"))
        {
            Mem::CreateMidHook(pHud9, 5, Hook_RenderHUD_DX9);
        }

        if (auto pMat11 = Mem::FindPattern("E8 ? ? ? ? A1 ? ? ? ? 6A 40 8D 55 BC 52 83 E8 80 B9 10 00 00 00 8D B5 7C FF FF FF"))
        {
            Mem::CreateMidHook(pMat11 + 5, 5, Hook_HUDPrimitiveMatrix);
        }
        else if (auto pMat9 = Mem::FindPattern("B9 10 00 00 00 8D 75 BC 8D BD 7C FF FF FF F3 A5"))
        {
            Mem::CreateMidHook(pMat9 + 16, 6, Hook_HUDPrimitiveMatrix);
        }

        if (auto pBuf = Mem::FindPatternAny(
                "55 8B EC 83 EC 54 A1 ? ? ? ? 33 C5 89 45 FC 8B 45 08 89 4D C0 8B 4D 0C 56 8B 75 10",
                "55 8B EC 83 EC 5C A1 ? ? ? ? 33 C5 89 45 FC 8B 45 0C 56 8B 75 10"))
        {
            Mem::CreateMidHook(pBuf, 6, Hook_RenderUIBuffer);
        }

        if (auto pBatch11 = Mem::FindPattern("E8 ? ? ? ? 8B 15 ? ? ? ? 8B 4B 08 F3 0F 7E 01"))
        {
            Mem::CreateMidHook(pBatch11 + 5, 6, Hook_UIBatchMatrices_DX11);
        }
        else if (auto pBatch9 = Mem::FindPattern("8B 7B 18 8B 08 03 D2 03 D2 03 D2 52 57 6A 29"))
        {
            Mem::CreateMidHook(pBatch9 + 11, 5, Hook_UIBatchMatrices_DX9);
        }

        // 3. Pillarbox bars on pause/covered menus intentionally disabled so pausing stays in full Ultrawide

        // 4. Screen-fade aspect
        auto [codeStart, codeSize] = Mem::GetCodeSection();
        auto fadeHits = Mem::FindPatterns(codeStart, codeSize,
            "F3 0F 10 0D ? ? ? ? F3 0F 11 4C 24 ? 05 ? ? ? ? 66 0F 5A C0 F3 0F 11 04 24 50 8B 45 08 50 E8 ? ? ? ? 83 C4 10 5D C3", 2);
        for (auto site : fadeHits)
        {
            Mem::MakeNOP(site, 8);
            Mem::CreateMidHook(site, 8, Hook_ScreenFade);
        }

        // 5. Reticle & mouse cursor alignment
        if (auto pSplit = Mem::FindPattern("E8 ? ? ? ? 88 45 EB E8"))
            g_IsSplitscreen = reinterpret_cast<IsSplitscreenFn>(Mem::GetBranchTarget(pSplit));
        if (auto pV2M = Mem::FindPattern("55 8B EC 83 EC 5C 89 4D A4 83 7D 10 00 75 0B 8B 4D A4 E8"))
            Mem::HookFunction(pV2M, &Hook_Viewport2Movie, g_OrigViewport2Movie);
        if (auto pRetCall = Mem::FindPattern("E8 ? ? ? ? 50 8D 45 B8 50 8B 8D 6C FF FF FF E8"))
            Mem::HookFunction(Mem::GetBranchTarget(pRetCall), &Hook_ReticlePos, g_OrigReticlePos);
        if (auto pMouseAlign = Mem::FindPattern("F3 0F 11 40 ? 5B 5E 8B E5 5D C3"))
        {
            Mem::MakeNOP(pMouseAlign, 5);
            Mem::CreateMidHook(pMouseAlign, 5, Hook_UIAlignment);
        }
        if (auto pPause11 = Mem::FindPattern("F3 0F 10 46 ? F3 0F 11 85 ? ? ? ? 8D 85"))
        {
            Mem::MakeNOP(pPause11, 5);
            Mem::CreateMidHook(pPause11, 5, Hook_PauseAspect);
        }
        else if (auto pPause9 = Mem::FindPattern("F3 0F 10 05 ? ? ? ? F3 0F 11 44 24 ? 8D 14 24"))
        {
            g_PauseAspectDX9 = *reinterpret_cast<const float**>(pPause9 + 4);
            Mem::MakeNOP(pPause9, 8);
            Mem::CreateMidHook(pPause9, 8, Hook_PauseAspect);
        }

        // 6. Camera Hor+ FOV, User FOV multiplier & ScreenCullBias
        if (auto pCull = Mem::FindPattern("55 8B EC E8 ? ? ? ? 8B C8 E8 ? ? ? ? 80 7D 08 00"))
        {
            g_GetLeadResource = reinterpret_cast<decltype(g_GetLeadResource)>(Mem::GetBranchTarget(pCull + 3));
            Mem::HookFunction(pCull, &Hook_TriggerScreenCullBias, g_OrigTriggerCullBias);
        }

        if (auto pEng = Mem::FindPattern("83 3D ? ? ? ? 00 75 09 A1 ? ? ? ? 85 C0 75 05 A1 ? ? ? ? C3"))
            g_GetEngine = reinterpret_cast<decltype(g_GetEngine)>(pEng);
        if (auto pActCam = Mem::FindPattern("80 79 4D 02 75 03 33 C0 C3 8B 81 A4 06 00 00 C3"))
            g_GetActorCamera = reinterpret_cast<decltype(g_GetActorCamera)>(pActCam);

        if (auto pTarget = Mem::FindPattern("F3 0F 10 46 34 0F 57 E4 0F 2E C4 D9 5D FC 9F F6 C4 44"))
            Mem::CreateMidHook(pTarget + 14, 10, Hook_CameraTarget); // 9F (1B) + F6 C4 44 (3B) + 0F 8B rel32 (6B) = 10B

        static constexpr const char* kCamDX11[4] = {
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 4B 4C F9 FF",
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 0B 4A F9 FF",
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 CB 47 F9 FF",
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 9B 45 F9 FF"
        };
        static constexpr const char* kCamDX9[4] = {
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 6B 96 F9 FF",
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 2B 94 F9 FF",
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 EB 91 F9 FF",
            "55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B F1 89 75 F0 8B 45 08 50 E8 BB 8F F9 FF"
        };
        const auto* camSigs = Mem::FindPattern(kCamDX11[0]) ? kCamDX11 : kCamDX9;
        Mem::HookFunction(Mem::FindPattern(camSigs[0]), &Hook_SceneOne, g_OrigSceneOne);
        Mem::HookFunction(Mem::FindPattern(camSigs[1]), &Hook_SceneTwo, g_OrigSceneTwo);
        Mem::HookFunction(Mem::FindPattern(camSigs[2]), &Hook_SceneTwoNF, g_OrigSceneTwoNF);
        Mem::HookFunction(Mem::FindPattern(camSigs[3]), &Hook_SceneOneNF, g_OrigSceneOneNF);

        // 7. Bink Video Resize Fix, Boot/Fullscreen Movie Aspect, & ValidateResolution
        auto pVidTex = Mem::FindPatternAny(
            "55 8B EC 83 EC 08 80 3D ? ? ? ? 00 57 0F 85 ? ? ? ? E8",
            "55 8B EC 83 EC 14 80 3D ? ? ? ? 00 53 56 57 0F 85");
        Logger::LogHook("UW.CreateVideoTextures", pVidTex);
        if (pVidTex)
            Mem::HookFunction(pVidTex, &Hook_CreateVideoTextures, g_OrigCreateVideoTextures);

        auto pValRes = Mem::FindPattern("55 8B EC 6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 83 EC 10 53 56 57 A1 ? ? ? ? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B D9 89 5D F0 33 F6 39 35 ? ? ? ?");
        Logger::LogHook("UW.ValidateResolution", pValRes);
        if (pValRes)
            Mem::HookFunction(pValRes, &Hook_ValidateResolution, g_OrigValidateRes);

        auto pBootMov = Mem::FindPatternAny(
            "55 8B EC 81 EC BC 00 00 00 A1 ? ? ? ? 33 C5 89 45 FC 53 8B 5D 08 56 E8 ? ? ? ? 83 7D 34 00 F3 0F 10 45 30",
            "55 8B EC 81 EC BC 00 00 00 A1 ? ? ? ? 33 C5 89 45 FC 53 56 8B 75 08 57 8B 7D 0C E8 ? ? ? ? F3 0F 10 45 30");
        Logger::LogHook("UW.BootMovie", pBootMov);
        if (pBootMov)
            Mem::HookFunction(pBootMov, &Hook_BootMovie, g_OrigBootMovie);

        auto pFsMov = Mem::FindPattern("8B 8E BC 00 00 00 89 55 B8 89 45 B4 8B 11 8B 52 28");
        Logger::LogHook("UW.FullScreenMovieRect", pFsMov);
        if (pFsMov)
            Mem::CreateMidHook(pFsMov, 6, Hook_FullScreenMovieRect);

        if (auto pClr11 = Mem::FindPattern("6A 01 6A 00 6A 00 8B CE E8 ? ? ? ? 33 C9 51 51 6A 3E 56 E8"))
        {
            g_MovieClearDX11 = reinterpret_cast<decltype(g_MovieClearDX11)>(Mem::GetBranchTarget(pClr11 + 8));
            Mem::CreateMidHook(pClr11 + 15, 5, Hook_ClearMovieDX11);
        }
        else if (auto pClr9 = Mem::FindPattern("6A 01 6A 00 6A 00 50 FF D2 33 D2 52 52 6A 3E 56 E8"))
        {
            Mem::CreateMidHook(pClr9 + 11, 5, Hook_ClearMovieDX9);
        }
        Logger::Log("Ultrawide hooks installed.");
    }
}

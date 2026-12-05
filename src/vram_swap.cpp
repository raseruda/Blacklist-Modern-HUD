#include "vram_swap.hpp"
#include "config.hpp"
#include "logger.hpp"
#include "pattern.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

namespace
{
    struct Payload
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> dxt5Bytes; // raw mip0 DXT5 blocks (DDS header stripped)
    };

    // category 1 = Controller (20 slots, 3 packs: 0=XboxSeries, 1=PS5, 2=Original)
    // category 2 = Reticle    (19 slots, 4 packs: 0=Minimalist, 1=Crosshair, 2=DotOnly, 3=Original)
    std::array<Payload, 20> g_CtrlPayloads[3];
    std::array<Payload, 19> g_RetPayloads[4];

    constexpr const char* kControllerCanonical[20] = {
        "ICON_IK_JOY1.dds", "ICON_IK_JOY2.dds", "ICON_IK_JOY3.dds", "ICON_IK_JOY4.dds",
        "ICON_IK_JOY5.dds", "ICON_IK_JOY6.dds", "ICON_IK_JOY7.dds", "ICON_IK_JOY8.dds",
        "ICON_IK_JOY9.dds", "ICON_IK_JOY10.dds", "ICON_IK_JOY11.dds", "ICON_IK_JOY12.dds",
        "ICON_IK_JOY13.dds", "ICON_IK_JOY14.dds", "ICON_IK_JOY15.dds", "ICON_IK_JOY16.dds",
        "ICON_IK_DPAD.dds", "ICON_IK_ANALOGUP.dds", "ICON_IK_UP.dds", "ICON_MISC_DPAD_LEFTRIGHT.dds"
    };

    constexpr const char* kReticleCanonical[19] = {
        "HUD_Reticles_HUD_Reticles.dds", "HUD_Reticles_I17.dds", "HUD_Reticles_RedDot16_G.dds",
        "HUD_Reticles_Ret_01.dds", "HUD_Reticles_Ret_01b.dds", "HUD_Reticles_Ret_02b.dds",
        "HUD_Reticles_Ret_03.dds", "HUD_Reticles_Ret_04.dds", "HUD_Reticles_Ret_06.dds",
        "Ret_Arrow.dds", "Ret_Dot.dds", "Ret_HitMark.dds", "Ret_LaserDot.dds",
        "Ret_LineLong.dds", "Ret_LineLongOther.dds", "Ret_LineShort.dds",
        "Ret_NoTarget.dds", "Ret_ShotGun.dds", "Ret_Triangle.dds"
    };

    bool LoadDDSPayload(const std::filesystem::path& path, Payload& out)
    {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f)
            return false;
        auto sz = static_cast<size_t>(f.tellg());
        if (sz < 144)
            return false;
        f.seekg(0);
        std::vector<uint8_t> raw(sz);
        f.read(reinterpret_cast<char*>(raw.data()), sz);
        if (std::memcmp(raw.data(), "DDS ", 4) != 0 || std::memcmp(raw.data() + 84, "DXT5", 4) != 0)
            return false;

        out.height = *reinterpret_cast<const uint32_t*>(raw.data() + 12);
        out.width  = *reinterpret_cast<const uint32_t*>(raw.data() + 16);
        out.dxt5Bytes.assign(raw.begin() + 128, raw.end());
        return true;
    }

    const Payload* GetActivePayload(uint8_t category, uint8_t slotId)
    {
        if (category == 1 && slotId >= 1 && slotId <= 20)
        {
            int pack = Config::EffectiveControllerPack() - 1;
            if (pack < 0 || pack > 2) pack = 0;
            const auto& p = g_CtrlPayloads[pack][slotId - 1];
            return p.dxt5Bytes.empty() ? nullptr : &p;
        }
        if (category == 2 && slotId >= 1 && slotId <= 19)
        {
            int style = std::clamp(Config::Get().reticleStyle, 0, 3);
            const auto& p = g_RetPayloads[style][slotId - 1];
            return p.dxt5Bytes.empty() ? nullptr : &p;
        }
        return nullptr;
    }

    bool MatchBMHTag(const uint8_t* blocks, size_t byteSize, uint8_t& outCategory, uint8_t& outSlot)
    {
        if (!blocks || byteSize < 16)
            return false;
        const uint8_t* tail = blocks + byteSize - 8;
        if (std::memcmp(tail, "BMH!", 4) == 0 && tail[7] == 0xA5)
        {
            outCategory = tail[4];
            outSlot     = tail[5];
            return (outCategory == 1 && outSlot >= 1 && outSlot <= 20) ||
                   (outCategory == 2 && outSlot >= 1 && outSlot <= 19);
        }
        return false;
    }

    // -----------------------------------------------------------------------
    // D3D11 Tracking & Hot-Swap
    // -----------------------------------------------------------------------
    struct TrackedDX11
    {
        ID3D11Texture2D* tex = nullptr;
        uint8_t category = 0;
        uint8_t slot = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    std::mutex g_DX11Mutex;
    std::vector<TrackedDX11> g_TrackedDX11;
    int g_AppliedCtrlDX11 = -1;
    int g_AppliedRetDX11  = -1;

    using CreateTexture2DFn = HRESULT(STDMETHODCALLTYPE*)(
        ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
    CreateTexture2DFn g_OrigCreateTexture2D = nullptr;

    HRESULT STDMETHODCALLTYPE Hook_CreateTexture2D(
        ID3D11Device* device,
        const D3D11_TEXTURE2D_DESC* pDesc,
        const D3D11_SUBRESOURCE_DATA* pInitialData,
        ID3D11Texture2D** ppTexture2D)
    {
        if (pDesc && pInitialData && pInitialData->pSysMem && ppTexture2D &&
            (pDesc->Format == DXGI_FORMAT_BC3_UNORM ||
             pDesc->Format == DXGI_FORMAT_BC3_UNORM_SRGB ||
             pDesc->Format == DXGI_FORMAT_BC3_TYPELESS) &&
            pDesc->MipLevels <= 1 && pDesc->ArraySize == 1)
        {
            size_t bw = (pDesc->Width + 3) / 4;
            size_t bh = (pDesc->Height + 3) / 4;
            size_t byteSize = bw * bh * 16;
            uint8_t cat = 0, slot = 0;
            if (MatchBMHTag(static_cast<const uint8_t*>(pInitialData->pSysMem), byteSize, cat, slot))
            {
                D3D11_TEXTURE2D_DESC descCopy = *pDesc;
                if (descCopy.Usage == D3D11_USAGE_IMMUTABLE)
                    descCopy.Usage = D3D11_USAGE_DEFAULT; // allow live UpdateSubresource

                D3D11_SUBRESOURCE_DATA initCopy = *pInitialData;
                if (const Payload* active = GetActivePayload(cat, slot))
                {
                    if (active->width == descCopy.Width && active->height == descCopy.Height &&
                        active->dxt5Bytes.size() == byteSize)
                    {
                        initCopy.pSysMem = active->dxt5Bytes.data();
                    }
                }

                HRESULT hr = g_OrigCreateTexture2D(device, &descCopy, &initCopy, ppTexture2D);
                if (SUCCEEDED(hr) && *ppTexture2D)
                {
                    (*ppTexture2D)->AddRef();
                    std::lock_guard lock(g_DX11Mutex);
                    g_TrackedDX11.push_back({ *ppTexture2D, cat, slot, descCopy.Width, descCopy.Height });
                    if (g_TrackedDX11.size() <= 12)
                        Logger::Log("VRAMSwap: Tracked DX11 cat=%u slot=%u (%ux%u)", cat, slot, descCopy.Width, descCopy.Height);
                }
                return hr;
            }
        }
        return g_OrigCreateTexture2D(device, pDesc, pInitialData, ppTexture2D);
    }

    // -----------------------------------------------------------------------
    // D3D9 Tracking & Hot-Swap (CreateTexture + LockRect/UnlockRect detection)
    // -----------------------------------------------------------------------
    struct TrackedDX9
    {
        IDirect3DTexture9* tex = nullptr;
        uint8_t category = 0;
        uint8_t slot = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    struct PendingDX9Lock
    {
        void* bits = nullptr;
        int pitch = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    std::mutex g_DX9Mutex;
    std::vector<TrackedDX9> g_TrackedDX9;
    std::vector<std::pair<IDirect3DTexture9*, PendingDX9Lock>> g_PendingDX9;
    int g_AppliedCtrlDX9 = -1;
    int g_AppliedRetDX9  = -1;

    using CreateTexture9Fn = HRESULT(STDMETHODCALLTYPE*)(
        IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
    using LockRect9Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
    using UnlockRect9Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT);

    CreateTexture9Fn g_OrigCreateTexture9 = nullptr;
    LockRect9Fn      g_OrigLockRect9 = nullptr;
    UnlockRect9Fn    g_OrigUnlockRect9 = nullptr;

    HRESULT STDMETHODCALLTYPE Hook_LockRect9(IDirect3DTexture9* tex, UINT level, D3DLOCKED_RECT* pLockedRect, const RECT* pRect, DWORD flags)
    {
        HRESULT hr = g_OrigLockRect9(tex, level, pLockedRect, pRect, flags);
        if (SUCCEEDED(hr) && level == 0 && !pRect && pLockedRect && pLockedRect->pBits)
        {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(tex->GetLevelDesc(0, &desc)) && desc.Format == D3DFMT_DXT5)
            {
                std::lock_guard lock(g_DX9Mutex);
                bool found = false;
                for (auto& kv : g_PendingDX9)
                {
                    if (kv.first == tex)
                    {
                        kv.second = { pLockedRect->pBits, pLockedRect->Pitch, desc.Width, desc.Height };
                        found = true;
                        break;
                    }
                }
                if (!found)
                    g_PendingDX9.push_back({ tex, { pLockedRect->pBits, pLockedRect->Pitch, desc.Width, desc.Height } });
            }
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Hook_UnlockRect9(IDirect3DTexture9* tex, UINT level)
    {
        if (level == 0)
        {
            PendingDX9Lock pending{};
            bool hasPending = false;
            {
                std::lock_guard lock(g_DX9Mutex);
                for (auto it = g_PendingDX9.begin(); it != g_PendingDX9.end(); ++it)
                {
                    if (it->first == tex)
                    {
                        pending = it->second;
                        g_PendingDX9.erase(it);
                        hasPending = true;
                        break;
                    }
                }
            }
            if (hasPending && pending.bits)
            {
                size_t bw = (pending.width + 3) / 4;
                size_t bh = (pending.height + 3) / 4;
                size_t rowBytes = bw * 16;
                const uint8_t* lastRow = static_cast<const uint8_t*>(pending.bits) + (bh - 1) * pending.pitch;
                uint8_t cat = 0, slot = 0;
                if (MatchBMHTag(lastRow, rowBytes, cat, slot))
                {
                    if (const Payload* active = GetActivePayload(cat, slot))
                    {
                        if (active->width == pending.width && active->height == pending.height)
                        {
                            for (size_t r = 0; r < bh; ++r)
                            {
                                std::memcpy(static_cast<uint8_t*>(pending.bits) + r * pending.pitch,
                                            active->dxt5Bytes.data() + r * rowBytes, rowBytes);
                            }
                        }
                    }
                    tex->AddRef();
                    std::lock_guard lock(g_DX9Mutex);
                    g_TrackedDX9.push_back({ tex, cat, slot, pending.width, pending.height });
                }
            }
        }
        return g_OrigUnlockRect9(tex, level);
    }

    HRESULT STDMETHODCALLTYPE Hook_CreateTexture9(
        IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage,
        D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** ppTex, HANDLE* pShared)
    {
        HRESULT hr = g_OrigCreateTexture9(dev, w, h, levels, usage, fmt, pool, ppTex, pShared);
        if (SUCCEEDED(hr) && ppTex && *ppTex && fmt == D3DFMT_DXT5 && levels == 1 && pool == D3DPOOL_MANAGED)
        {
            static std::once_flag s_TexHookOnce;
            std::call_once(s_TexHookOnce, [&]()
            {
                auto vt = *reinterpret_cast<uintptr_t**>(*ppTex);
                Mem::HookFunction(vt[19], &Hook_LockRect9, g_OrigLockRect9);
                Mem::HookFunction(vt[20], &Hook_UnlockRect9, g_OrigUnlockRect9);
            });
        }
        return hr;
    }
}

namespace VRAMSwap
{
    void InitPayloads()
    {
        const char* ctrlDirs[3] = { "XboxSeries", "PS5", "Original" };
        for (int p = 0; p < 3; ++p)
        {
            for (int i = 0; i < 20; ++i)
                LoadDDSPayload(Globals::AssetsDir / "Controller" / ctrlDirs[p] / kControllerCanonical[i], g_CtrlPayloads[p][i]);
        }

        const char* retDirs[4] = { "Minimalist", "Crosshair", "DotOnly", "Original" };
        for (int p = 0; p < 4; ++p)
        {
            for (int i = 0; i < 19; ++i)
                LoadDDSPayload(Globals::AssetsDir / "Reticles" / retDirs[p] / kReticleCanonical[i], g_RetPayloads[p][i]);
        }
    }

    void HookD3D11Device(ID3D11Device* device)
    {
        if (!device || g_OrigCreateTexture2D)
            return;
        auto vt = *reinterpret_cast<uintptr_t**>(device);
        if (Mem::HookFunction(vt[5], &Hook_CreateTexture2D, g_OrigCreateTexture2D))
            Logger::Log("VRAMSwap: Hooked ID3D11Device::CreateTexture2D (0x%08X)", static_cast<unsigned int>(vt[5]));
        else
            Logger::Log("VRAMSwap: FAILED to hook ID3D11Device::CreateTexture2D (0x%08X)", static_cast<unsigned int>(vt[5]));
    }

    void HookD3D9Device(IDirect3DDevice9* device)
    {
        if (!device || g_OrigCreateTexture9)
            return;
        auto vt = *reinterpret_cast<uintptr_t**>(device);
        if (Mem::HookFunction(vt[23], &Hook_CreateTexture9, g_OrigCreateTexture9))
            Logger::Log("VRAMSwap: Hooked IDirect3DDevice9::CreateTexture (0x%08X)", static_cast<unsigned int>(vt[23]));
        else
            Logger::Log("VRAMSwap: FAILED to hook IDirect3DDevice9::CreateTexture (0x%08X)", static_cast<unsigned int>(vt[23]));
    }

    void TickD3D11(ID3D11Device*, ID3D11DeviceContext* ctx)
    {
        if (!ctx)
            return;
        int curCtrl = Config::EffectiveControllerPack();
        int curRet  = std::clamp(Config::Get().reticleStyle, 0, 3);
        if (curCtrl == g_AppliedCtrlDX11 && curRet == g_AppliedRetDX11)
            return;

        bool ctrlChanged = (curCtrl != g_AppliedCtrlDX11);
        bool retChanged  = (curRet != g_AppliedRetDX11);
        g_AppliedCtrlDX11 = curCtrl;
        g_AppliedRetDX11  = curRet;

        std::lock_guard lock(g_DX11Mutex);
        for (auto it = g_TrackedDX11.begin(); it != g_TrackedDX11.end();)
        {
            // Weak COM ref check: if only we hold a reference (refcount == 1 after Release), prune it
            it->tex->AddRef();
            ULONG rc = it->tex->Release();
            if (rc <= 1)
            {
                it->tex->Release();
                it = g_TrackedDX11.erase(it);
                continue;
            }
            if ((it->category == 1 && ctrlChanged) || (it->category == 2 && retChanged))
            {
                if (const Payload* p = GetActivePayload(it->category, it->slot))
                {
                    if (p->width == it->width && p->height == it->height)
                    {
                        UINT rowPitch = ((it->width + 3) / 4) * 16;
                        ctx->UpdateSubresource(it->tex, 0, nullptr, p->dxt5Bytes.data(), rowPitch, 0);
                    }
                }
            }
            ++it;
        }
    }

    void TickD3D9(IDirect3DDevice9*)
    {
        int curCtrl = Config::EffectiveControllerPack();
        int curRet  = std::clamp(Config::Get().reticleStyle, 0, 3);
        if (curCtrl == g_AppliedCtrlDX9 && curRet == g_AppliedRetDX9)
            return;

        bool ctrlChanged = (curCtrl != g_AppliedCtrlDX9);
        bool retChanged  = (curRet != g_AppliedRetDX9);
        g_AppliedCtrlDX9 = curCtrl;
        g_AppliedRetDX9  = curRet;

        std::lock_guard lock(g_DX9Mutex);
        for (auto it = g_TrackedDX9.begin(); it != g_TrackedDX9.end();)
        {
            it->tex->AddRef();
            ULONG rc = it->tex->Release();
            if (rc <= 1)
            {
                it->tex->Release();
                it = g_TrackedDX9.erase(it);
                continue;
            }
            if ((it->category == 1 && ctrlChanged) || (it->category == 2 && retChanged))
            {
                if (const Payload* p = GetActivePayload(it->category, it->slot))
                {
                    if (p->width == it->width && p->height == it->height && g_OrigLockRect9 && g_OrigUnlockRect9)
                    {
                        D3DLOCKED_RECT lr{};
                        if (SUCCEEDED(g_OrigLockRect9(it->tex, 0, &lr, nullptr, 0)) && lr.pBits)
                        {
                            size_t bh = (it->height + 3) / 4;
                            size_t rowBytes = ((it->width + 3) / 4) * 16;
                            for (size_t r = 0; r < bh; ++r)
                            {
                                std::memcpy(static_cast<uint8_t*>(lr.pBits) + r * lr.Pitch,
                                            p->dxt5Bytes.data() + r * rowBytes, rowBytes);
                            }
                            g_OrigUnlockRect9(it->tex, 0);
                        }
                    }
                }
            }
            ++it;
        }
    }

    void OnD3D9BeforeReset()
    {
        // D3DPOOL_MANAGED textures survive Reset, just clear pending locks
        std::lock_guard lock(g_DX9Mutex);
        g_PendingDX9.clear();
    }
}

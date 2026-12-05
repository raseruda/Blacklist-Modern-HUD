#include "overlay_ui.hpp"
#include "config.hpp"
#include "hud_scaler.hpp"
#include "input_hook.hpp"
#include "localization.hpp"
#include "logger.hpp"
#include "pattern.hpp"
#include "ultrawide.hpp"
#include "vram_swap.hpp"

#include <d3d11.h>
#include <d3d9.h>
#include <dxgi.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <mutex>

namespace
{
    bool g_ImGuiReady = false;
    bool g_StyleApplied = false;

    // D3D11 State
    IDXGISwapChain*         g_SwapChain = nullptr;
    ID3D11Device*           g_D3D11Device = nullptr;
    ID3D11DeviceContext*    g_D3D11Context = nullptr;
    ID3D11RenderTargetView* g_D3D11RTV = nullptr;

    using D3D11CreateFn         = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    using D3D11CreateDeviceFn   = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    using CreateDXGIFactoryFn   = HRESULT(WINAPI*)(REFIID, void**);
    using CreateDXGIFactory1Fn  = HRESULT(WINAPI*)(REFIID, void**);
    using DXGICreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
    using Present11Fn           = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
    using ResizeBuffers11Fn     = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

    D3D11CreateFn         g_OrigD3D11Create = nullptr;
    D3D11CreateDeviceFn   g_OrigD3D11CreateDevice = nullptr;
    CreateDXGIFactoryFn   g_OrigCreateDXGIFactory = nullptr;
    CreateDXGIFactory1Fn  g_OrigCreateDXGIFactory1 = nullptr;
    DXGICreateSwapChainFn g_OrigDXGICreateSwapChain = nullptr;
    Present11Fn           g_OrigPresent11 = nullptr;
    ResizeBuffers11Fn     g_OrigResizeBuffers11 = nullptr;

    // D3D9 State
    IDirect3DDevice9* g_D3D9Device = nullptr;
    using Direct3DCreate9Fn = IDirect3D9* (WINAPI*)(UINT);
    using CreateDevice9Fn   = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
    using Present9Fn        = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    using Reset9Fn          = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

    Direct3DCreate9Fn g_OrigDirect3DCreate9 = nullptr;
    CreateDevice9Fn   g_OrigCreateDevice9 = nullptr;
    Present9Fn        g_OrigPresent9 = nullptr;
    Reset9Fn          g_OrigReset9 = nullptr;

    bool OwnedWindow(HWND hwnd)
    {
        DWORD pid = 0;
        return hwnd && GetWindowThreadProcessId(hwnd, &pid) && pid == GetCurrentProcessId();
    }

    void ApplyFourthEchelonTheme()
    {
        if (g_StyleApplied)
            return;
        g_StyleApplied = true;

        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowRounding    = 6.0f;
        st.ChildRounding     = 4.0f;
        st.FrameRounding     = 4.0f;
        st.GrabRounding      = 4.0f;
        st.PopupRounding     = 4.0f;
        st.TabRounding       = 4.0f;
        st.WindowBorderSize  = 1.0f;
        st.FrameBorderSize   = 1.0f;
        st.WindowPadding     = ImVec2(14.0f, 12.0f);
        st.FramePadding      = ImVec2(8.0f, 5.0f);
        st.ItemSpacing       = ImVec2(10.0f, 7.0f);
        st.GrabMinSize       = 12.0f;

        ImVec4* c = st.Colors;
        c[ImGuiCol_Text]                 = ImVec4(0.92f, 0.96f, 0.95f, 1.00f);
        c[ImGuiCol_TextDisabled]         = ImVec4(0.45f, 0.54f, 0.52f, 1.00f);
        c[ImGuiCol_WindowBg]             = ImVec4(0.05f, 0.07f, 0.09f, 0.94f);
        c[ImGuiCol_ChildBg]              = ImVec4(0.07f, 0.10f, 0.12f, 0.70f);
        c[ImGuiCol_PopupBg]              = ImVec4(0.06f, 0.09f, 0.11f, 0.96f);
        c[ImGuiCol_Border]               = ImVec4(0.18f, 0.85f, 0.54f, 0.35f);
        c[ImGuiCol_FrameBg]              = ImVec4(0.10f, 0.14f, 0.17f, 1.00f);
        c[ImGuiCol_FrameBgHovered]       = ImVec4(0.14f, 0.22f, 0.25f, 1.00f);
        c[ImGuiCol_FrameBgActive]        = ImVec4(0.16f, 0.28f, 0.27f, 1.00f);
        c[ImGuiCol_TitleBg]              = ImVec4(0.04f, 0.06f, 0.08f, 1.00f);
        c[ImGuiCol_TitleBgActive]        = ImVec4(0.06f, 0.12f, 0.14f, 1.00f);
        c[ImGuiCol_CheckMark]            = ImVec4(0.18f, 0.92f, 0.56f, 1.00f);
        c[ImGuiCol_SliderGrab]           = ImVec4(0.18f, 0.86f, 0.54f, 0.90f);
        c[ImGuiCol_SliderGrabActive]     = ImVec4(0.28f, 0.98f, 0.64f, 1.00f);
        c[ImGuiCol_Button]               = ImVec4(0.11f, 0.20f, 0.22f, 1.00f);
        c[ImGuiCol_ButtonHovered]        = ImVec4(0.16f, 0.42f, 0.34f, 1.00f);
        c[ImGuiCol_ButtonActive]         = ImVec4(0.18f, 0.68f, 0.46f, 1.00f);
        c[ImGuiCol_Header]               = ImVec4(0.14f, 0.38f, 0.30f, 0.70f);
        c[ImGuiCol_HeaderHovered]        = ImVec4(0.18f, 0.52f, 0.40f, 0.85f);
        c[ImGuiCol_HeaderActive]         = ImVec4(0.18f, 0.70f, 0.48f, 1.00f);
        c[ImGuiCol_Tab]                  = ImVec4(0.08f, 0.13f, 0.16f, 1.00f);
        c[ImGuiCol_TabHovered]           = ImVec4(0.16f, 0.44f, 0.35f, 1.00f);
        c[ImGuiCol_TabSelected]          = ImVec4(0.15f, 0.54f, 0.40f, 1.00f);
        c[ImGuiCol_Separator]            = ImVec4(0.18f, 0.85f, 0.54f, 0.25f);
    }

    void DrawCustomVectorReticle(const HudScaler::LiveReticleState& ret)
    {
        const auto& cfg = Config::Get();
        if (!ret.visible || cfg.reticleStyle < 0 || cfg.reticleStyle > 2)
            return;

        const auto& io = ImGui::GetIO();
        const float sw = io.DisplaySize.x;
        const float sh = io.DisplaySize.y;
        if (sw <= 1.0f || sh <= 1.0f)
            return;

        const float aspect = Ultrawide::GetAspectRatio();
        constexpr float kRefAspect = 16.0f / 9.0f;
        float cx = 0.0f, cy = 0.0f;
        if (cfg.ultrawideEnabled && !Globals::FusionFixPresent && aspect > kRefAspect + 0.01f)
        {
            const float mw = 720.0f * aspect;
            cx = ((ret.stageX + (mw - 1280.0f) * 0.5f) / mw) * sw;
            cy = (ret.stageY / 720.0f) * sh;
        }
        else if (cfg.ultrawideEnabled && !Globals::FusionFixPresent && aspect < kRefAspect - 0.01f)
        {
            const float mh = 1280.0f / aspect;
            cx = (ret.stageX / 1280.0f) * sw;
            cy = ((ret.stageY + (mh - 720.0f) * 0.5f) / mh) * sh;
        }
        else
        {
            cx = (ret.stageX / 1280.0f) * sw;
            cy = (ret.stageY / 720.0f) * sh;
        }

        const int a = static_cast<int>(std::clamp(ret.alpha / 100.0f, 0.35f, 1.0f) * 248.0f);
        ImU32 fg = IM_COL32(250, 252, 255, a);
        if (ret.colorState == 0)
            fg = IM_COL32(255, 48, 48, a);
        else if (ret.colorState == 2)
            fg = IM_COL32(55, 235, 130, a);
        const ImU32 bg = IM_COL32(0, 0, 0, static_cast<int>(a * 0.80f));

        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const float u = cfg.reticleScale * (sh / 1080.0f);
        const ImVec2 center(cx, cy);

        auto drawFilledBar = [&](float x0, float y0, float x1, float y1, float pad)
        {
            dl->AddRectFilled(ImVec2(x0 - pad, y0 - pad), ImVec2(x1 + pad, y1 + pad), bg, 1.5f * u);
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), fg, 0.5f * u);
        };

        if (cfg.reticleStyle == 0)
        {
            // Minimalista Preenchida (HD - Muda de Cor): 4 bold solid bars + solid center dot
            const float gap = 7.5f * u;
            const float len = 19.5f * u;
            const float hw  = 2.2f * u;
            const float pad = 1.4f * u;

            drawFilledBar(cx - hw, cy - len, cx + hw, cy - gap, pad);
            drawFilledBar(cx - hw, cy + gap, cx + hw, cy + len, pad);
            drawFilledBar(cx - len, cy - hw, cx - gap, cy + hw, pad);
            drawFilledBar(cx + gap, cy - hw, cx + len, cy + hw, pad);

            dl->AddCircleFilled(center, 5.2f * u, bg, 28);
            dl->AddCircleFilled(center, 3.4f * u, fg, 28);
        }
        else if (cfg.reticleStyle == 1)
        {
            // Mira Circular em Cruz (HD - Muda de Cor): outer & inner bold rings + solid center dot + 4 crossing solid bars
            const float rIn   = 12.0f * u;
            const float rOut  = 31.0f * u;
            const float hw    = 1.7f * u;
            const float pad   = 1.2f * u;

            // Dark contrast backing strokes first
            dl->AddCircle(center, 22.0f * u, bg, 64, 5.6f * u);
            dl->AddCircle(center, 8.5f * u, bg, 48, 4.8f * u);
            dl->AddCircleFilled(center, 5.4f * u, bg, 28);
            dl->AddRectFilled(ImVec2(cx - hw - pad, cy - rOut - pad), ImVec2(cx + hw + pad, cy - rIn + pad), bg, 1.5f * u);
            dl->AddRectFilled(ImVec2(cx - hw - pad, cy + rIn - pad), ImVec2(cx + hw + pad, cy + rOut + pad), bg, 1.5f * u);
            dl->AddRectFilled(ImVec2(cx - rOut - pad, cy - hw - pad), ImVec2(cx - rIn + pad, cy + hw + pad), bg, 1.5f * u);
            dl->AddRectFilled(ImVec2(cx + rIn - pad, cy - hw - pad), ImVec2(cx + rOut + pad, cy + hw + pad), bg, 1.5f * u);

            // Bold solid foreground elements
            dl->AddCircle(center, 22.0f * u, fg, 64, 3.2f * u);
            dl->AddCircle(center, 8.5f * u, fg, 48, 2.6f * u);
            dl->AddCircleFilled(center, 3.6f * u, fg, 28);
            dl->AddRectFilled(ImVec2(cx - hw, cy - rOut), ImVec2(cx + hw, cy - rIn), fg, 0.5f * u);
            dl->AddRectFilled(ImVec2(cx - hw, cy + rIn), ImVec2(cx + hw, cy + rOut), fg, 0.5f * u);
            dl->AddRectFilled(ImVec2(cx - rOut, cy - hw), ImVec2(cx - rIn, cy + hw), fg, 0.5f * u);
            dl->AddRectFilled(ImVec2(cx + rIn, cy - hw), ImVec2(cx + rOut, cy + hw), fg, 0.5f * u);
        }
        else if (cfg.reticleStyle == 2)
        {
            // Apenas Ponto Central (HD - Muda de Cor): bold solid center dot
            dl->AddCircleFilled(center, 7.4f * u, bg, 32);
            dl->AddCircleFilled(center, 5.0f * u, fg, 32);
        }
    }

    void LoadMultilingualFonts()
    {
        auto& io = ImGui::GetIO();
        static ImVector<ImWchar> s_GlyphRanges;
        s_GlyphRanges.clear();

        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
        static const ImWchar kLatinExtended[] = { 0x00A0, 0x024F, 0 };
        builder.AddRanges(kLatinExtended);
        builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());

        std::string allText = Localization::CollectAllGlyphs();
        if (!allText.empty())
            builder.AddText(allText.c_str(), allText.c_str() + allText.size());
        builder.BuildRanges(&s_GlyphRanges);

        auto fileExists = [](const char* p) {
            std::error_code ec;
            return std::filesystem::exists(p, ec);
        };

        const char* baseFont = fileExists("C:\\Windows\\Fonts\\segoeui.ttf") ? "C:\\Windows\\Fonts\\segoeui.ttf"
                             : fileExists("C:\\Windows\\Fonts\\arial.ttf")   ? "C:\\Windows\\Fonts\\arial.ttf"
                                                                             : nullptr;
        if (baseFont)
        {
            ImFontConfig baseCfg;
            baseCfg.OversampleH = 2;
            baseCfg.OversampleV = 2;
            io.Fonts->AddFontFromFileTTF(baseFont, 17.0f, &baseCfg, s_GlyphRanges.Data);

            auto mergeFont = [&](const char* fontPath, float sizePx)
            {
                if (!fileExists(fontPath))
                    return;
                ImFontConfig mcfg;
                mcfg.MergeMode = true;
                mcfg.OversampleH = 1;
                mcfg.OversampleV = 1;
                io.Fonts->AddFontFromFileTTF(fontPath, sizePx, &mcfg, s_GlyphRanges.Data);
            };

            mergeFont("C:\\Windows\\Fonts\\msjh.ttc", 18.0f);
            if (fileExists("C:\\Windows\\Fonts\\YuGothM.ttc"))
                mergeFont("C:\\Windows\\Fonts\\YuGothM.ttc", 18.0f);
            else
                mergeFont("C:\\Windows\\Fonts\\msgothic.ttc", 17.0f);
        }
        else
        {
            io.Fonts->AddFontDefault();
        }
        io.Fonts->Build();
    }

    void SectionHeader(const char* title, bool first = false)
    {
        if (!first)
        {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
        }
        ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.95f, 1.0f), "%s", title);
        ImGui::Spacing();
    }

    void OptionDesc(const char* text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.65f, 0.74f, 0.73f, 1.0f));
        ImGui::Indent(8.0f);
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - 8.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::Unindent(8.0f);
        ImGui::PopStyleColor();
        ImGui::Spacing();
    }

    void RenderModMenu()
    {
        if (!Globals::MenuOpen.load())
            return;

        ApplyFourthEchelonTheme();

        const auto& s = Localization::GetStrings();
        const auto& io = ImGui::GetIO();
        ImGui::SetNextWindowSize(ImVec2(640.0f, 760.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                                ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));

        bool open = Globals::MenuOpen.load();
        if (ImGui::Begin(s.windowTitle, &open, ImGuiWindowFlags_NoCollapse))
        {
            auto& cfg = Config::Get();
            bool changed = false;

            // Top live status bar
            float aspect = Ultrawide::GetAspectRatio();
            ImGui::TextColored(ImVec4(0.18f, 0.92f, 0.56f, 1.0f),
                               s.statusLineFmt,
                               Globals::IsDX9 ? "DirectX 9" : "DirectX 11",
                               Globals::ScreenWidth.load(), Globals::ScreenHeight.load(),
                               aspect,
                               Globals::FusionFixPresent ? s.vfsFusionFix : s.vfsMemory);
            ImGui::Separator();

            if (ImGui::BeginChild("SettingsScroll", ImVec2(0.0f, -44.0f), false))
            {
                ImGui::PushItemWidth(260.0f);

                // 1. Language
                SectionHeader(s.secLanguage, true);
                std::array<const char*, 17> langItems{};
                Localization::BuildLanguageComboItems(s, langItems);
                if (ImGui::Combo(s.lblLanguageMode, &cfg.languageMode, langItems.data(), static_cast<int>(langItems.size())))
                    changed = true;
                ImGui::TextDisabled(s.lblDetectedLanguage,
                                    Localization::GetLanguageDisplayName(Localization::GetDetectedGameLanguage()));
                OptionDesc(s.descLanguageMode);

                // 2. Ultrawide & Camera FOV
                SectionHeader(s.secUltrawide);
                if (Globals::FusionFixPresent)
                {
                    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "%s", s.msgFusionFixActive);
                }
                else
                {
                    if (ImGui::Checkbox(s.chkUltrawide, &cfg.ultrawideEnabled))
                        changed = true;
                    OptionDesc(s.descUltrawide);

                    if (ImGui::Combo(s.lblHudAnchoring, &cfg.ultrawideHudMode, s.uwModes.data(), static_cast<int>(s.uwModes.size())))
                        changed = true;
                    OptionDesc(s.descHudAnchoring);

                    if (cfg.ultrawideHudMode == 2)
                    {
                        if (ImGui::SliderFloat(s.lblCustomAspect, &cfg.customHudAspect, 1.333f, 3.556f, "%.2f:1"))
                            changed = true;
                        OptionDesc(s.descCustomAspect);
                    }

                    if (ImGui::SliderFloat(s.lblFovMultiplier, &cfg.fovMultiplier, 0.75f, 1.40f, "%.2fx"))
                        changed = true;
                    OptionDesc(s.descFovMultiplier);
                }

                // 3. HD Modern Reticles
                SectionHeader(s.secReticle);
                if (ImGui::Combo(s.lblReticleStyle, &cfg.reticleStyle, s.reticleStyles.data(), static_cast<int>(s.reticleStyles.size())))
                    changed = true;
                OptionDesc(s.descReticleStyle);

                float retPct = cfg.reticleScale * 100.0f;
                if (ImGui::SliderFloat(s.lblReticleScale, &retPct, 25.0f, 150.0f, "%.0f%%"))
                {
                    cfg.reticleScale = retPct / 100.0f;
                    changed = true;
                }
                OptionDesc(s.descReticleScale);

                // 4. Granular HUD Scaling & Position
                SectionHeader(s.secHudScale);
                auto pctSlider = [&](const char* label, const char* desc, float& val, float lo, float hi)
                {
                    float pct = val * 100.0f;
                    if (ImGui::SliderFloat(label, &pct, lo, hi, "%.0f%%"))
                    {
                        val = pct / 100.0f;
                        changed = true;
                    }
                    OptionDesc(desc);
                };

                pctSlider(s.lblGlobalHudScale, s.descGlobalHudScale, cfg.globalHudScale, 50.0f, 150.0f);
                pctSlider(s.lblRadarScale, s.descRadarScale, cfg.radarScale, 50.0f, 150.0f);
                pctSlider(s.lblGadgetsAmmoScale, s.descGadgetsAmmoScale, cfg.gadgetsAmmoScale, 50.0f, 150.0f);
                pctSlider(s.lblHostilesObjectivesScale, s.descHostilesObjectivesScale, cfg.hostilesObjectivesScale, 50.0f, 150.0f);
                pctSlider(s.lblWorldIconsScale, s.descWorldIconsScale, cfg.worldIconsScale, 50.0f, 150.0f);
                pctSlider(s.lblMenusTextScale, s.descMenusTextScale, cfg.menusTextScale, 50.0f, 150.0f);

                // 5. Subtitles & 4K Font Cache
                SectionHeader(s.secSubtitles);
                pctSlider(s.lblSubtitleScale, s.descSubtitleScale, cfg.subtitleScale, 50.0f, 200.0f);

                if (ImGui::SliderFloat(s.lblSubtitleOffset, &cfg.subtitleBottomOffset, -250.0f, 100.0f, "%.0f px"))
                    changed = true;
                OptionDesc(s.descSubtitleOffset);

                if (ImGui::Checkbox(s.chkHdVectorFontCache, &cfg.hdVectorFontCache))
                    changed = true;
                OptionDesc(s.descHdVectorFontCache);

                // 6. Modern Controller Icons
                SectionHeader(s.secController);
                if (ImGui::Combo(s.lblControllerMode, &cfg.controllerIconMode, s.ctrlModes.data(), static_cast<int>(s.ctrlModes.size())))
                    changed = true;
                int det = Globals::DetectedController.load();
                ImGui::Text(s.lblDetectedController, det == 2 ? s.detectedPlayStation : s.detectedXbox);
                OptionDesc(s.descControllerMode);

                ImGui::PopItemWidth();
            }
            ImGui::EndChild();

            ImGui::Separator();
            if (ImGui::Button(s.btnReset))
            {
                Config::ResetDefaults();
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button(s.btnSave))
            {
                Config::Save();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("  %s", s.hintCloseMenu);

            if (changed)
                Config::MarkDirty();
        }
        ImGui::End();

        if (!open)
            InputHook::ToggleMenu();
    }

    // -----------------------------------------------------------------------
    // DirectX 11 Backend
    // -----------------------------------------------------------------------
    void CreateDX11RTV()
    {
        if (!g_SwapChain || !g_D3D11Device)
            return;
        ID3D11Texture2D* backBuffer = nullptr;
        if (SUCCEEDED(g_SwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))) && backBuffer)
        {
            D3D11_TEXTURE2D_DESC desc{};
            backBuffer->GetDesc(&desc);
            Globals::ScreenWidth.store(static_cast<int>(desc.Width));
            Globals::ScreenHeight.store(static_cast<int>(desc.Height));
            g_D3D11Device->CreateRenderTargetView(backBuffer, nullptr, &g_D3D11RTV);
            backBuffer->Release();
        }
    }

    void ReleaseDX11RTV()
    {
        if (g_D3D11RTV)
        {
            g_D3D11RTV->Release();
            g_D3D11RTV = nullptr;
        }
    }

    HRESULT STDMETHODCALLTYPE Hook_Present11(IDXGISwapChain* chain, UINT syncInterval, UINT flags)
    {
        if (chain == g_SwapChain && !(flags & DXGI_PRESENT_TEST))
        {
            if (!g_ImGuiReady)
            {
                DXGI_SWAP_CHAIN_DESC sd{};
                if (SUCCEEDED(chain->GetDesc(&sd)))
                {
                    if (!g_D3D11Device)
                        chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_D3D11Device));
                    if (g_D3D11Device && !g_D3D11Context)
                        g_D3D11Device->GetImmediateContext(&g_D3D11Context);

                    if (g_D3D11Device && g_D3D11Context)
                    {
                        InputHook::AttachWindow(sd.OutputWindow);
                        CreateDX11RTV();
                        Logger::Log("D3D11 ImGui initialized: %dx%d HWND=0x%p",
                                    Globals::ScreenWidth.load(), Globals::ScreenHeight.load(), sd.OutputWindow);

                        ImGui::CreateContext();
                        LoadMultilingualFonts();
                        auto& io = ImGui::GetIO();
                        io.IniFilename = nullptr;
                        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
                        ImGui_ImplWin32_Init(sd.OutputWindow);
                        ImGui_ImplDX11_Init(g_D3D11Device, g_D3D11Context);
                        g_ImGuiReady = true;
                    }
                }
            }

            if (g_ImGuiReady)
            {
                VRAMSwap::TickD3D11(g_D3D11Device, g_D3D11Context);
                InputHook::PollPerFrame();

                const bool menuOpen = Globals::MenuOpen.load();
                const auto& cfg = Config::Get();
                const auto ret = HudScaler::GetLiveReticleState();
                const bool wantReticle = !menuOpen && (cfg.reticleStyle >= 0 && cfg.reticleStyle <= 2) && ret.visible;

                if (menuOpen || wantReticle)
                {
                    if (!g_D3D11RTV)
                        CreateDX11RTV();
                    if (g_D3D11RTV)
                    {
                        ImGui_ImplDX11_NewFrame();
                        ImGui_ImplWin32_NewFrame();
                        ImGui::NewFrame();
                        if (menuOpen)
                            RenderModMenu();
                        else
                            DrawCustomVectorReticle(ret);
                        ImGui::Render();
                        g_D3D11Context->OMSetRenderTargets(1, &g_D3D11RTV, nullptr);
                        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                    }
                }
            }
        }
        return g_OrigPresent11(chain, syncInterval, flags);
    }

    HRESULT STDMETHODCALLTYPE Hook_ResizeBuffers11(IDXGISwapChain* chain, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
    {
        if (chain == g_SwapChain)
            ReleaseDX11RTV();
        HRESULT hr = g_OrigResizeBuffers11(chain, count, w, h, fmt, flags);
        if (chain == g_SwapChain && SUCCEEDED(hr))
            CreateDX11RTV();
        return hr;
    }

    void AttachDX11SwapChain(IDXGISwapChain* swapChain, ID3D11Device* deviceHint)
    {
        if (!swapChain)
            return;

        DXGI_SWAP_CHAIN_DESC actual{};
        if (FAILED(swapChain->GetDesc(&actual)) || !OwnedWindow(actual.OutputWindow))
            return;

        ID3D11Device* dev = deviceHint;
        if (!dev)
        {
            ID3D11Device* queried = nullptr;
            if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&queried))) && queried)
            {
                dev = queried;
                queried->Release();
            }
        }

        if (g_ImGuiReady && dev && dev != g_D3D11Device)
        {
            ReleaseDX11RTV();
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            g_ImGuiReady   = false;
            g_StyleApplied = false;
        }

        if (g_SwapChain != swapChain)
        {
            ReleaseDX11RTV();
            g_SwapChain = swapChain;
        }

        g_D3D11Device  = dev;
        g_D3D11Context = nullptr;
        if (g_D3D11Device)
            VRAMSwap::HookD3D11Device(g_D3D11Device);

        auto* vt = *reinterpret_cast<uintptr_t**>(g_SwapChain);
        if (!g_OrigPresent11)
            Mem::HookFunction(vt[8], &Hook_Present11, g_OrigPresent11);
        if (!g_OrigResizeBuffers11)
            Mem::HookFunction(vt[13], &Hook_ResizeBuffers11, g_OrigResizeBuffers11);

        Logger::Log("OverlayUI: Attached DXGI SwapChain=0x%p Device=0x%p Window=0x%p (%ux%u)",
                    g_SwapChain, g_D3D11Device, actual.OutputWindow,
                    actual.BufferDesc.Width, actual.BufferDesc.Height);
    }

    HRESULT WINAPI Hook_D3D11CreateDevice(
        IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
        const D3D_FEATURE_LEVEL* levels, UINT numLevels, UINT sdkVersion,
        ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext)
    {
        HRESULT hr = g_OrigD3D11CreateDevice(adapter, driverType, software, flags, levels, numLevels, sdkVersion,
                                             ppDevice, pFeatureLevel, ppImmediateContext);
        if (SUCCEEDED(hr) && ppDevice && *ppDevice)
            VRAMSwap::HookD3D11Device(*ppDevice);
        return hr;
    }

    HRESULT WINAPI Hook_D3D11Create(
        IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
        const D3D_FEATURE_LEVEL* levels, UINT numLevels, UINT sdkVersion,
        const DXGI_SWAP_CHAIN_DESC* pSwapDesc, IDXGISwapChain** ppSwapChain,
        ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext)
    {
        HRESULT hr = g_OrigD3D11Create(adapter, driverType, software, flags, levels, numLevels, sdkVersion,
                                       pSwapDesc, ppSwapChain, ppDevice, pFeatureLevel, ppImmediateContext);
        if (SUCCEEDED(hr))
        {
            if (ppDevice && *ppDevice)
                VRAMSwap::HookD3D11Device(*ppDevice);
            if (ppSwapChain && *ppSwapChain)
                AttachDX11SwapChain(*ppSwapChain, ppDevice ? *ppDevice : nullptr);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Hook_DXGICreateSwapChain(
        IDXGIFactory* factory, IUnknown* pDevice, DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain)
    {
        HRESULT hr = g_OrigDXGICreateSwapChain(factory, pDevice, pDesc, ppSwapChain);
        if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain)
        {
            ID3D11Device* dev = nullptr;
            if (pDevice && SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev)
                dev->Release();
            AttachDX11SwapChain(*ppSwapChain, dev);
        }
        return hr;
    }

    void HookDXGIFactoryVTable(void* pFactory)
    {
        if (!pFactory || g_OrigDXGICreateSwapChain)
            return;
        auto* vt = *reinterpret_cast<uintptr_t**>(pFactory);
        if (Mem::HookFunction(vt[10], &Hook_DXGICreateSwapChain, g_OrigDXGICreateSwapChain))
            Logger::Log("OverlayUI: Hooked IDXGIFactory::CreateSwapChain (0x%08X)", static_cast<unsigned int>(vt[10]));
    }

    HRESULT WINAPI Hook_CreateDXGIFactory(REFIID riid, void** ppFactory)
    {
        HRESULT hr = g_OrigCreateDXGIFactory(riid, ppFactory);
        if (SUCCEEDED(hr) && ppFactory && *ppFactory)
            HookDXGIFactoryVTable(*ppFactory);
        return hr;
    }

    HRESULT WINAPI Hook_CreateDXGIFactory1(REFIID riid, void** ppFactory)
    {
        HRESULT hr = g_OrigCreateDXGIFactory1(riid, ppFactory);
        if (SUCCEEDED(hr) && ppFactory && *ppFactory)
            HookDXGIFactoryVTable(*ppFactory);
        return hr;
    }

    // -----------------------------------------------------------------------
    // DirectX 9 Backend
    // -----------------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE Hook_Present9(IDirect3DDevice9* device, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty)
    {
        if (device == g_D3D9Device)
        {
            if (!g_ImGuiReady)
            {
                D3DDEVICE_CREATION_PARAMETERS cp{};
                if (SUCCEEDED(device->GetCreationParameters(&cp)) && cp.hFocusWindow)
                {
                    InputHook::AttachWindow(cp.hFocusWindow);
                    ImGui::CreateContext();
                    LoadMultilingualFonts();
                    auto& io = ImGui::GetIO();
                    io.IniFilename = nullptr;
                    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
                    ImGui_ImplWin32_Init(cp.hFocusWindow);
                    ImGui_ImplDX9_Init(device);
                    g_ImGuiReady = true;
                }
            }

            if (g_ImGuiReady)
            {
                IDirect3DSurface9* bb = nullptr;
                if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
                {
                    D3DSURFACE_DESC desc{};
                    if (SUCCEEDED(bb->GetDesc(&desc)))
                    {
                        Globals::ScreenWidth.store(static_cast<int>(desc.Width));
                        Globals::ScreenHeight.store(static_cast<int>(desc.Height));
                    }
                    bb->Release();
                }

                VRAMSwap::TickD3D9(device);
                InputHook::PollPerFrame();

                const bool menuOpen = Globals::MenuOpen.load();
                const auto& cfg = Config::Get();
                const auto ret = HudScaler::GetLiveReticleState();
                const bool wantReticle = !menuOpen && (cfg.reticleStyle >= 0 && cfg.reticleStyle <= 2) && ret.visible;

                if (menuOpen || wantReticle)
                {
                    ImGui_ImplDX9_NewFrame();
                    ImGui_ImplWin32_NewFrame();
                    ImGui::NewFrame();
                    if (menuOpen)
                        RenderModMenu();
                    else
                        DrawCustomVectorReticle(ret);
                    ImGui::EndFrame();
                    if (device->BeginScene() >= 0)
                    {
                        ImGui::Render();
                        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
                        device->EndScene();
                    }
                }
            }
        }
        return g_OrigPresent9(device, src, dst, wnd, dirty);
    }

    HRESULT STDMETHODCALLTYPE Hook_Reset9(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pParams)
    {
        if (device == g_D3D9Device)
        {
            VRAMSwap::OnD3D9BeforeReset();
            if (g_ImGuiReady)
                ImGui_ImplDX9_InvalidateDeviceObjects();
        }
        HRESULT hr = g_OrigReset9(device, pParams);
        if (device == g_D3D9Device && SUCCEEDED(hr) && g_ImGuiReady)
            ImGui_ImplDX9_CreateDeviceObjects();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Hook_CreateDevice9(
        IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focusWnd, DWORD behavior,
        D3DPRESENT_PARAMETERS* pParams, IDirect3DDevice9** ppDevice)
    {
        HWND targetWnd = (pParams && pParams->hDeviceWindow) ? pParams->hDeviceWindow : focusWnd;
        HRESULT hr = g_OrigCreateDevice9(d3d, adapter, type, focusWnd, behavior, pParams, ppDevice);
        if (SUCCEEDED(hr) && ppDevice && *ppDevice && OwnedWindow(targetWnd))
        {
            g_D3D9Device = *ppDevice;
            VRAMSwap::HookD3D9Device(g_D3D9Device);
            auto* vt = *reinterpret_cast<uintptr_t**>(g_D3D9Device);
            Mem::HookFunction(vt[16], &Hook_Reset9, g_OrigReset9);
            Mem::HookFunction(vt[17], &Hook_Present9, g_OrigPresent9);
        }
        return hr;
    }

    IDirect3D9* WINAPI Hook_Direct3DCreate9(UINT sdkVersion)
    {
        IDirect3D9* d3d = g_OrigDirect3DCreate9(sdkVersion);
        if (d3d)
        {
            static std::once_flag s_Once;
            std::call_once(s_Once, [&]()
            {
                auto* vt = *reinterpret_cast<uintptr_t**>(d3d);
                Mem::HookFunction(vt[16], &Hook_CreateDevice9, g_OrigCreateDevice9);
            });
        }
        return d3d;
    }
}

namespace OverlayUI
{
    void Init()
    {
        if (!Globals::IsDX9)
        {
            HMODULE hD3D11 = LoadLibraryW(L"d3d11.dll");
            HMODULE hDXGI  = LoadLibraryW(L"dxgi.dll");

            auto pD3D11Dev = hD3D11 ? reinterpret_cast<uintptr_t>(GetProcAddress(hD3D11, "D3D11CreateDevice")) : 0;
            auto pD3D11SC  = hD3D11 ? reinterpret_cast<uintptr_t>(GetProcAddress(hD3D11, "D3D11CreateDeviceAndSwapChain")) : 0;
            auto pDxgi0    = hDXGI  ? reinterpret_cast<uintptr_t>(GetProcAddress(hDXGI,  "CreateDXGIFactory")) : 0;
            auto pDxgi1    = hDXGI  ? reinterpret_cast<uintptr_t>(GetProcAddress(hDXGI,  "CreateDXGIFactory1")) : 0;

            Logger::LogHook("Overlay.D3D11CreateDev",  (pD3D11Dev && Mem::HookFunction(pD3D11Dev, &Hook_D3D11CreateDevice, g_OrigD3D11CreateDevice)) ? pD3D11Dev : 0);
            Logger::LogHook("Overlay.D3D11CreateSC",   (pD3D11SC  && Mem::HookFunction(pD3D11SC,  &Hook_D3D11Create,       g_OrigD3D11Create))       ? pD3D11SC  : 0);
            Logger::LogHook("Overlay.CreateDXGIFactory",  (pDxgi0 && Mem::HookFunction(pDxgi0,    &Hook_CreateDXGIFactory, g_OrigCreateDXGIFactory)) ? pDxgi0    : 0);
            Logger::LogHook("Overlay.CreateDXGIFactory1", (pDxgi1 && Mem::HookFunction(pDxgi1,    &Hook_CreateDXGIFactory1,g_OrigCreateDXGIFactory1))? pDxgi1    : 0);
        }
        else
        {
            HMODULE hD3D9 = LoadLibraryW(L"d3d9.dll");
            auto pD3D9 = hD3D9 ? reinterpret_cast<uintptr_t>(GetProcAddress(hD3D9, "Direct3DCreate9")) : 0;
            if (pD3D9 && Mem::HookFunction(pD3D9, &Hook_Direct3DCreate9, g_OrigDirect3DCreate9))
            {
                Logger::LogHook("Overlay.Direct3DCreate9", pD3D9);
            }
            else
            {
                g_OrigDirect3DCreate9 = reinterpret_cast<Direct3DCreate9Fn>(
                    Mem::HookIAT(GetModuleHandleW(nullptr), "d3d9.dll", "Direct3DCreate9", &Hook_Direct3DCreate9));
                Logger::LogHook("Overlay.Direct3DCreate9IAT", reinterpret_cast<uintptr_t>(g_OrigDirect3DCreate9));
            }
        }
    }
}

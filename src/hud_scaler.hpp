#pragma once

#include <cstdint>

namespace HudScaler
{
    struct LiveReticleState
    {
        bool visible = false;
        float stageX = 640.0f;
        float stageY = 360.0f;
        float alpha = 100.0f;
        int colorState = 1; // 0 = Red (Enemy), 1 = White (Neutral), 2 = Green (Friendly)
    };

    void Init();
    void Update(uintptr_t uiManager, bool covered);
    LiveReticleState GetLiveReticleState();
    bool IsActivelyAiming();
}

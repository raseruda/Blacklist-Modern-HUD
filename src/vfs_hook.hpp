#pragma once

namespace VFS
{
    void Init();
    // Resolves a game-internal asset path to an on-disk override relative to src\SYSTEM,
    // or nullptr if the original UMD asset should be loaded.
    const char* ResolveOverride(const char* path);
}

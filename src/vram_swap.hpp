#pragma once

#include <d3d11.h>
#include <d3d9.h>
#include <cstdint>

namespace VRAMSwap
{
    // Load raw DXT5 blocks from disk into RAM for instant zero-I/O GPU hot-swapping
    void InitPayloads();

    // Hook device texture creation (called when D3D11Device or D3D9Device is captured)
    void HookD3D11Device(ID3D11Device* device);
    void HookD3D9Device(IDirect3DDevice9* device);

    // Called every Present() to apply pack changes immediately to live GPU textures
    void TickD3D11(ID3D11Device* device, ID3D11DeviceContext* ctx);
    void TickD3D9(IDirect3DDevice9* device);

    // Clear DX9 tracked resources before IDirect3DDevice9::Reset if needed
    void OnD3D9BeforeReset();
}

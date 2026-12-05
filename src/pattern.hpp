#pragma once

#include <windows.h>
#include <MinHook.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace Mem
{
    inline std::pair<uintptr_t, size_t> GetModuleRange(HMODULE mod = nullptr)
    {
        if (!mod)
            mod = GetModuleHandleW(nullptr);
        if (!mod)
            return { 0, 0 };
        auto base = reinterpret_cast<uintptr_t>(mod);
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return { 0, 0 };
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return { 0, 0 };
        return { base, nt->OptionalHeader.SizeOfImage };
    }

    inline std::pair<uintptr_t, size_t> GetCodeSection(HMODULE mod = nullptr)
    {
        if (!mod)
            mod = GetModuleHandleW(nullptr);
        if (!mod)
            return { 0, 0 };
        auto base = reinterpret_cast<uintptr_t>(mod);
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
        auto sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if (std::memcmp(sec[i].Name, ".text", 5) == 0)
                return { base + sec[i].VirtualAddress, sec[i].Misc.VirtualSize };
        }
        return { base, nt->OptionalHeader.SizeOfImage };
    }

    inline std::vector<uintptr_t> FindPatterns(uintptr_t start, size_t size, std::string_view sig, size_t maxResults = 8)
    {
        std::vector<int> bytes;
        bytes.reserve(64);
        for (size_t i = 0; i < sig.size();)
        {
            if (sig[i] == ' ')
            {
                ++i;
                continue;
            }
            if (sig[i] == '?')
            {
                bytes.push_back(-1);
                while (i < sig.size() && sig[i] == '?')
                    ++i;
                continue;
            }
            if (i + 1 >= sig.size())
                break;
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return 0;
            };
            bytes.push_back((hexVal(sig[i]) << 4) | hexVal(sig[i + 1]));
            i += 2;
        }

        std::vector<uintptr_t> results;
        if (bytes.empty() || size < bytes.size())
            return results;

        const auto* data = reinterpret_cast<const uint8_t*>(start);
        const size_t n = bytes.size();
        const size_t limit = size - n + 1;

        for (size_t i = 0; i < limit; ++i)
        {
            if (bytes[0] != -1 && data[i] != static_cast<uint8_t>(bytes[0]))
                continue;
            bool ok = true;
            for (size_t j = 1; j < n; ++j)
            {
                if (bytes[j] != -1 && data[i + j] != static_cast<uint8_t>(bytes[j]))
                {
                    ok = false;
                    break;
                }
            }
            if (ok)
            {
                results.push_back(start + i);
                if (results.size() >= maxResults)
                    break;
            }
        }
        return results;
    }

    inline uintptr_t FindPattern(std::string_view sig, ptrdiff_t offset = 0)
    {
        auto [start, size] = GetCodeSection();
        auto hits = FindPatterns(start, size, sig, 1);
        return hits.empty() ? 0 : hits[0] + offset;
    }

    inline uintptr_t FindPatternAny(std::string_view sig1, std::string_view sig2, ptrdiff_t offset = 0)
    {
        if (auto p = FindPattern(sig1, offset))
            return p;
        return FindPattern(sig2, offset);
    }

    inline uintptr_t GetBranchTarget(uintptr_t callSite)
    {
        if (!callSite)
            return 0;
        int32_t rel = *reinterpret_cast<const int32_t*>(callSite + 1);
        return callSite + 5 + rel;
    }

    template<typename T>
    inline void Write(uintptr_t addr, const T& val)
    {
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<void*>(addr), sizeof(T), PAGE_EXECUTE_READWRITE, &oldProt);
        *reinterpret_cast<T*>(addr) = val;
        VirtualProtect(reinterpret_cast<void*>(addr), sizeof(T), oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), sizeof(T));
    }

    inline void MakeNOP(uintptr_t addr, size_t count)
    {
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<void*>(addr), count, PAGE_EXECUTE_READWRITE, &oldProt);
        std::memset(reinterpret_cast<void*>(addr), 0x90, count);
        VirtualProtect(reinterpret_cast<void*>(addr), count, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), count);
    }

    inline void MakeCALL(uintptr_t addr, void* target, size_t nopExtra = 0)
    {
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<void*>(addr), 5 + nopExtra, PAGE_EXECUTE_READWRITE, &oldProt);
        *reinterpret_cast<uint8_t*>(addr) = 0xE8;
        *reinterpret_cast<int32_t*>(addr + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (addr + 5));
        if (nopExtra > 0)
            std::memset(reinterpret_cast<void*>(addr + 5), 0x90, nopExtra);
        VirtualProtect(reinterpret_cast<void*>(addr), 5 + nopExtra, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), 5 + nopExtra);
    }

    inline void WriteJmp(uintptr_t from, uintptr_t to)
    {
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<void*>(from), 5, PAGE_EXECUTE_READWRITE, &oldProt);
        *reinterpret_cast<uint8_t*>(from) = 0xE9;
        *reinterpret_cast<int32_t*>(from + 1) = static_cast<int32_t>(to - (from + 5));
        VirtualProtect(reinterpret_cast<void*>(from), 5, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(from), 5);
    }

    template<typename Fn>
    inline bool HookFunction(uintptr_t target, void* detour, Fn& original)
    {
        if (!target)
            return false;
        void* origPtr = nullptr;
        if (MH_CreateHook(reinterpret_cast<void*>(target), detour, &origPtr) != MH_OK)
            return false;
        if (MH_EnableHook(reinterpret_cast<void*>(target)) != MH_OK)
            return false;
        original = reinterpret_cast<Fn>(origPtr);
        return true;
    }

    // Replace an IAT entry in a loaded PE module
    inline void* HookIAT(HMODULE mod, const char* dllName, const char* funcName, void* replacement, uint16_t ordinalFallback = 0)
    {
        if (!mod)
            mod = GetModuleHandleW(nullptr);
        auto base = reinterpret_cast<uintptr_t>(mod);
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE)
            return nullptr;
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress)
            return nullptr;

        auto imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
        for (; imp->Name; ++imp)
        {
            const char* name = reinterpret_cast<const char*>(base + imp->Name);
            if (_stricmp(name, dllName) != 0)
                continue;

            auto oft = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
            auto ft  = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + imp->FirstThunk);

            for (; oft->u1.AddressOfData; ++oft, ++ft)
            {
                bool match = false;
                if (IMAGE_SNAP_BY_ORDINAL32(oft->u1.Ordinal))
                {
                    if (ordinalFallback && IMAGE_ORDINAL32(oft->u1.Ordinal) == ordinalFallback)
                        match = true;
                }
                else
                {
                    auto ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + oft->u1.AddressOfData);
                    if (funcName && std::strcmp(ibn->Name, funcName) == 0)
                        match = true;
                }
                if (match)
                {
                    void* orig = reinterpret_cast<void*>(ft->u1.Function);
                    DWORD oldProt = 0;
                    VirtualProtect(&ft->u1.Function, sizeof(DWORD), PAGE_READWRITE, &oldProt);
                    ft->u1.Function = reinterpret_cast<DWORD>(replacement);
                    VirtualProtect(&ft->u1.Function, sizeof(DWORD), oldProt, &oldProt);
                    return orig;
                }
            }
        }
        return nullptr;
    }

    // Minimal x86 register context + mid-function trampoline builder using VirtualAlloc
    struct Regs
    {
        uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
        uint32_t eflags;
        uint32_t eip;
        // XMM0..XMM3 saved on stack (16 bytes each)
        uint8_t xmm[4][16];
    };
    static_assert(offsetof(Regs, edi) == 0, "Regs::edi offset mismatch");
    static_assert(offsetof(Regs, eax) == 28, "Regs::eax offset mismatch");
    static_assert(offsetof(Regs, eflags) == 32, "Regs::eflags offset mismatch");
    static_assert(offsetof(Regs, eip) == 36, "Regs::eip offset mismatch");
    static_assert(offsetof(Regs, xmm) == 40, "Regs::xmm offset mismatch");
    static_assert(sizeof(Regs) == 104, "sizeof(Regs) mismatch");

    using MidCallback = void(__cdecl*)(Regs& regs);

    // Creates a naked mid-hook overwriting `overwriteBytes` (>= 5) at `site`.
    // Note: overwritten instructions must be position-independent (no relative CALL/JMP inside stolen bytes).
    inline bool CreateMidHook(uintptr_t site, size_t overwriteBytes, MidCallback cb)
    {
        if (!site || overwriteBytes < 5)
            return false;

        uint8_t* stub = static_cast<uint8_t*>(VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!stub)
            return false;

        // Stack layout inside stub before calling cb(&regs):
        // We allocate Regs on stack (aligned to 16 bytes for XMM movdqa/movdqu)
        // Simpler & alignment-safe: sub esp, 108; use movdqu for XMM0..3!
        // Regs size = 10 * 4 (40) + 4 * 16 (64) = 104 bytes (+8 padding for alignment = 112).
        // Let's lay out Regs cleanly without alignment traps (movdqu):
        //   [esp+0..31]  : pushad (edi, esi, ebp, orig_esp, ebx, edx, ecx, eax) -> offsets 0..28!
        //   Wait: pushad pushes eax, ecx, edx, ebx, esp, ebp, esi, edi -> edi is at [esp+0], eax at [esp+28]!
        //   Exact match with Regs::edi..eax!
        //   Let's build exact machine code:
        size_t p = 0;
        auto emit = [&](std::initializer_list<uint8_t> b) {
            for (uint8_t v : b) stub[p++] = v;
        };
        auto emit32 = [&](uint32_t v) {
            std::memcpy(stub + p, &v, 4);
            p += 4;
        };

        // Allocate space for xmm[4][16] (64) + eip (4) + eflags (4) = 72 bytes, then pushad (32) = 104 bytes total!
        emit({ 0x83, 0xEC, 0x48 });             // sub esp, 72
        // Save xmm0..xmm3 at [esp+8], [esp+24], [esp+40], [esp+56]
        emit({ 0xF3, 0x0F, 0x7F, 0x44, 0x24, 0x08 }); // movdqu [esp+8], xmm0
        emit({ 0xF3, 0x0F, 0x7F, 0x4C, 0x24, 0x18 }); // movdqu [esp+24], xmm1
        emit({ 0xF3, 0x0F, 0x7F, 0x54, 0x24, 0x28 }); // movdqu [esp+40], xmm2
        emit({ 0xF3, 0x0F, 0x7F, 0x5C, 0x24, 0x38 }); // movdqu [esp+56], xmm3
        // Save eflags at [esp+0]
        emit({ 0x9C });                               // pushfd
        emit({ 0x8F, 0x04, 0x24 });                   // pop dword ptr [esp]
        // Default eip = site + overwriteBytes at [esp+4]
        emit({ 0xC7, 0x44, 0x24, 0x04 }); emit32(static_cast<uint32_t>(site + overwriteBytes));
        // pushad -> 32 bytes; now Regs* is ESP!
        emit({ 0x60 });                               // pushad
        // Fix Regs.esp to original ESP (ESP + 104)
        emit({ 0x8D, 0x44, 0x24, 0x68 });             // lea eax, [esp+104]
        emit({ 0x89, 0x44, 0x24, 0x0C });             // mov [esp+12], eax
        // Call cb(&regs)
        emit({ 0x54 });                               // push esp
        emit({ 0xB8 }); emit32(reinterpret_cast<uint32_t>(cb)); // mov eax, cb
        emit({ 0xFF, 0xD0 });                         // call eax
        emit({ 0x83, 0xC4, 0x04 });                   // add esp, 4
        // Restore popad (ignores ESP)
        emit({ 0x61 });                               // popad
        // Restore xmm0..3
        emit({ 0xF3, 0x0F, 0x6F, 0x44, 0x24, 0x08 }); // movdqu xmm0, [esp+8]
        emit({ 0xF3, 0x0F, 0x6F, 0x4C, 0x24, 0x18 }); // movdqu xmm1, [esp+24]
        emit({ 0xF3, 0x0F, 0x6F, 0x54, 0x24, 0x28 }); // movdqu xmm2, [esp+40]
        emit({ 0xF3, 0x0F, 0x6F, 0x5C, 0x24, 0x38 }); // movdqu xmm3, [esp+56]
        // Check if callback redirected regs.eip BEFORE restoring eflags
        emit({ 0x81, 0x7C, 0x24, 0x04 }); emit32(static_cast<uint32_t>(site + overwriteBytes));
        size_t jeDispPos = p + 1;
        emit({ 0x74, 0x00 });                         // je normal_path (patched dynamically)

        // Redirect path: place target EIP at [esp+68], restore eax & eflags, lea esp, [esp+68], ret
        emit({ 0x87, 0x44, 0x24, 0x04 });             // xchg eax, [esp+4]
        emit({ 0x89, 0x44, 0x24, 0x44 });             // mov [esp+68], eax
        emit({ 0x8B, 0x44, 0x24, 0x04 });             // mov eax, [esp+4]
        emit({ 0xFF, 0x34, 0x24 });                   // push dword ptr [esp]
        emit({ 0x9D });                               // popfd
        emit({ 0x8D, 0x64, 0x24, 0x44 });             // lea esp, [esp+68] (preserves EFLAGS)
        emit({ 0xC3 });                               // ret

        // normal_path:
        stub[jeDispPos] = static_cast<uint8_t>(p - (jeDispPos + 1));
        emit({ 0xFF, 0x34, 0x24 });                   // push dword ptr [esp]
        emit({ 0x9D });                               // popfd
        emit({ 0x8D, 0x64, 0x24, 0x48 });             // lea esp, [esp+72] (preserves EFLAGS!)
        // Copy and relocate stolen bytes (handles 0F 8x rel32, E8/E9 rel32, and 7x rel8)
        const auto* src = reinterpret_cast<const uint8_t*>(site);
        for (size_t i = 0; i < overwriteBytes;)
        {
            if (i + 6 <= overwriteBytes && src[i] == 0x0F && (src[i + 1] & 0xF0) == 0x80)
            {
                int32_t oldRel = *reinterpret_cast<const int32_t*>(src + i + 2);
                uintptr_t target = (site + i + 6) + oldRel;
                int32_t newRel = static_cast<int32_t>(target - (reinterpret_cast<uintptr_t>(stub) + p + 6));
                stub[p++] = 0x0F;
                stub[p++] = src[i + 1];
                emit32(static_cast<uint32_t>(newRel));
                i += 6;
            }
            else if (i + 5 <= overwriteBytes && (src[i] == 0xE8 || src[i] == 0xE9))
            {
                int32_t oldRel = *reinterpret_cast<const int32_t*>(src + i + 1);
                uintptr_t target = (site + i + 5) + oldRel;
                int32_t newRel = static_cast<int32_t>(target - (reinterpret_cast<uintptr_t>(stub) + p + 5));
                stub[p++] = src[i];
                emit32(static_cast<uint32_t>(newRel));
                i += 5;
            }
            else if (i + 2 <= overwriteBytes && (src[i] & 0xF0) == 0x70)
            {
                int8_t oldRel = static_cast<int8_t>(src[i + 1]);
                uintptr_t target = (site + i + 2) + oldRel;
                int32_t newRel = static_cast<int32_t>(target - (reinterpret_cast<uintptr_t>(stub) + p + 6));
                stub[p++] = 0x0F;
                stub[p++] = static_cast<uint8_t>(0x80 | (src[i] & 0x0F));
                emit32(static_cast<uint32_t>(newRel));
                i += 2;
            }
            else
            {
                stub[p++] = src[i++];
            }
        }
        // Jump back to site + overwriteBytes
        emit({ 0xE9 });
        emit32(static_cast<uint32_t>((site + overwriteBytes) - (reinterpret_cast<uintptr_t>(stub) + p + 4)));

        // Patch site with JMP to stub + NOPs
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<void*>(site), overwriteBytes, PAGE_EXECUTE_READWRITE, &oldProt);
        *reinterpret_cast<uint8_t*>(site) = 0xE9;
        *reinterpret_cast<int32_t*>(site + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(stub) - (site + 5));
        for (size_t i = 5; i < overwriteBytes; ++i)
            *reinterpret_cast<uint8_t*>(site + i) = 0x90;
        VirtualProtect(reinterpret_cast<void*>(site), overwriteBytes, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(site), overwriteBytes);
        return true;
    }
}

#pragma once

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <mutex>

namespace Logger
{
    inline std::mutex g_Mutex;
    inline HANDLE g_Handle = INVALID_HANDLE_VALUE;

    inline void WriteRaw(const char* buf, size_t len)
    {
        if (g_Handle == INVALID_HANDLE_VALUE || !buf || !len)
            return;
        DWORD written = 0;
        WriteFile(g_Handle, buf, static_cast<DWORD>(len), &written, nullptr);
    }

    inline void Init(const std::filesystem::path& logPath)
    {
        std::lock_guard lock(g_Mutex);
        if (g_Handle != INVALID_HANDLE_VALUE)
            return;

        DWORD creation = OPEN_ALWAYS;
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &attr))
        {
            FILETIME nowFt{};
            GetSystemTimeAsFileTime(&nowFt);
            ULARGE_INTEGER nowU{}, modU{};
            nowU.LowPart  = nowFt.dwLowDateTime;
            nowU.HighPart = nowFt.dwHighDateTime;
            modU.LowPart  = attr.ftLastWriteTime.dwLowDateTime;
            modU.HighPart = attr.ftLastWriteTime.dwHighDateTime;
            if (nowU.QuadPart > modU.QuadPart && (nowU.QuadPart - modU.QuadPart) > 100000000ULL)
                creation = CREATE_ALWAYS;
        }
        else
        {
            creation = CREATE_ALWAYS;
        }

        g_Handle = CreateFileW(
            logPath.c_str(),
            FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            creation,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);

        if (g_Handle != INVALID_HANDLE_VALUE)
        {
            LARGE_INTEGER sz{};
            if (GetFileSizeEx(g_Handle, &sz) && sz.QuadPart == 0)
            {
                static constexpr char kBanner[] = "=== Blacklist Modern HUD Diagnostic Log ===\r\n";
                WriteRaw(kBanner, sizeof(kBanner) - 1);
            }
        }
    }

    inline void Close()
    {
        std::lock_guard lock(g_Mutex);
        if (g_Handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(g_Handle);
            g_Handle = INVALID_HANDLE_VALUE;
        }
    }

    inline void Log(const char* fmt, ...)
    {
        std::lock_guard lock(g_Mutex);
        if (g_Handle == INVALID_HANDLE_VALUE)
            return;

        SYSTEMTIME st{};
        GetLocalTime(&st);
        char line[1024];
        int hdrLen = std::snprintf(
            line, sizeof(line),
            "[%02d:%02d:%02d.%03d][PID %lu] ",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            static_cast<unsigned long>(GetCurrentProcessId()));
        if (hdrLen < 0)
            hdrLen = 0;

        va_list args;
        va_start(args, fmt);
        int bodyLen = std::vsnprintf(
            line + hdrLen,
            sizeof(line) - static_cast<size_t>(hdrLen) - 3,
            fmt,
            args);
        va_end(args);

        size_t total = static_cast<size_t>(hdrLen) + (bodyLen > 0 ? static_cast<size_t>(bodyLen) : 0);
        if (total > sizeof(line) - 3)
            total = sizeof(line) - 3;
        line[total++] = '\r';
        line[total++] = '\n';
        line[total] = '\0';
        WriteRaw(line, total);
    }

    inline void LogHook(const char* name, uintptr_t addr)
    {
        Log("Hook %-28s : %s (0x%08X)", name, addr ? "OK" : "MISS", static_cast<unsigned int>(addr));
    }
}

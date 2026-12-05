cmake_minimum_required(VERSION 3.20)
project(BlacklistModernHUD LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# MinHook x86 static library
add_library(minhook STATIC
    third_party/minhook/src/buffer.c
    third_party/minhook/src/hook.c
    third_party/minhook/src/trampoline.c
    third_party/minhook/src/hde/hde32.c
)
target_include_directories(minhook PUBLIC third_party/minhook/include)
target_compile_definitions(minhook PRIVATE WIN32_LEAN_AND_MEAN)

# Dear ImGui static library (Win32 + DX9 + DX11)
add_library(imgui STATIC
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/imgui_impl_win32.cpp
    third_party/imgui/imgui_impl_dx9.cpp
    third_party/imgui/imgui_impl_dx11.cpp
)
target_include_directories(imgui PUBLIC third_party/imgui)
target_compile_definitions(imgui PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

# Main mod DLL (compiled as version.dll proxy + ASI export)
add_library(version SHARED
    src/version.def
    src/version_proxy.cpp
    src/dllmain.cpp
    src/config.cpp
    src/localization.cpp
    src/vfs_hook.cpp
    src/vram_swap.cpp
    src/ultrawide.cpp
    src/hud_scaler.cpp
    src/input_hook.cpp
    src/overlay_ui.cpp
)

set_target_properties(version PROPERTIES
    OUTPUT_NAME "version"
    PREFIX ""
    SUFFIX ".dll"
)

target_include_directories(version PRIVATE src third_party/imgui third_party/minhook/include)
target_compile_definitions(version PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(version PRIVATE /W3 /MP /EHsc /utf-8)
endif()

target_link_libraries(version PRIVATE
    minhook
    imgui
    advapi32
    user32
    gdi32
    imm32
    d3d9
    d3d11
    dxgi
)

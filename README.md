# Splinter Cell: Blacklist — Modern HUD & Ultrawide Mod

A native 32-bit C++20 mod (`version.dll` proxy + `InitializeASI` ASI export) for **Tom Clancy's Splinter Cell: Blacklist** (`Blacklist_DX11_game.exe` & `Blacklist_game.exe`). Built to modernize the HUD, menus, reticles, subtitles, controller prompts, FOV, and Ultrawide support without modifying a single game `.umd` archive on disk.

---

## Key Features

- **Native Ultrawide (`21:9` / `32:9`) & Full-Screen Menus:**
  - Removes 3D/2D letterboxing and pillarboxing across gameplay, cutscenes, Bink videos, SMI, and Pause menus.
  - Fixes Scaleform projection matrices, cull rectangles, world-projected reticle coordinates, and mouse cursor alignment.
- **Gameplay FOV Control (`0.75x – 1.40x`):**
  - Smooth Hor+ FOV scaling in tangent space so cover transitions, crouching, standing, sprinting, and aiming never snap or fight camera interpolation.
- **Granular HUD Size & Position Control:**
  - **HUD Anchoring:** Switch live between `16:9 Mode (Centered HUD)`, `21:9 / Native Mode (Screen Edges)`, or `Custom Safe Zone Aspect`.
  - **Independent Scale Sliders:** Global HUD Scale (`50%–150%`), Radar / Minimap, Gadgets / Weapons / Ammo, Hostiles & Objectives, 3D World Interaction Icons, and Menus / Texts / Notifications.
- **Independent Subtitles & Anti-Aliased 4K Font Cache:**
  - Separate **Subtitle Size (`50%–200%`)** and **Vertical Position (`-250 px` to `+100 px`)** applied directly on Scaleform's `SubtitleText` DisplayObject, preserving 100% of accents and non-Latin alphabets (PT, RU, JP, KR, CHT, etc.).
  - Upgrades Scaleform's glyph cache to `2048x2048 x 4` (`MaxSlotHeight = 192`, `MaxRasterScale = 4.0`) with `EdgeAA` enabled for crisp, smooth anti-aliased text up to 4K.
- **HD Solid-Filled Vector Reticles (with Target Color Shift):**
  - Choose live between **Minimalist Filled (HD)**, **Circle Crosshair (HD)**, **Center Dot Only (HD)**, or **Original (720p)** with an independent size slider (`25%–150%`).
  - Automatically changes color to vivid red on enemies and tactical green on friendlies, while hiding the low-res vanilla 720p crosshair and preventing the Win32 menu cursor from leaking while aiming.
- **Modern HD Controller Prompts (`Xbox Series X|S` & `PlayStation 5 DualSense`):**
  - Crisp `64x64` outline-style HD button icons hot-swapped directly in VRAM (Zero restart needed).
  - Supports **Auto-Detect** (correctly distinguishes DualSense/DualShock HID `VID_054C` from standard XInput without mistaking audio dongles/headsets), **Xbox Series X|S**, **PlayStation 5 DualSense**, and **Original (Xbox 360)**.
- **Single-Page Categorized Menu (`HOME`) in 16 Languages:**
  - Press **`HOME`** anytime to open/close the Dear ImGui overlay (automatically locks camera, firing, and gamepad inputs while open and persists to `BlacklistModernHUD.ini`).
  - All settings are laid out on **one scrollable page grouped by category**, with a **detailed description** under every single option.
  - Auto-detects the game's installed language and supports manual switching across **16 languages**:
    *Português (Brasil), English, Deutsch, Français, Italiano, Español (España), 繁體中文, Русский, 日本語, Polski, Dansk, Nederlands, Norsk, Svenska, Magyar, Čeština*.
- **Non-Destructive & Compatible:**
  - Uses an in-memory VFS override hook (`FFileManagerArc` / `FFileManagerLinear`) + safe `version.dll` proxy (compatible with **ReShade**, **DXVK**, **Special K**, and **FusionFix**).

---

## Screenshots Gallery

### 1. Native Ultrawide 21:9 & Crisp 4K HUD
![Ultrawide 21:9 HUD Overview](docs/screenshots/01_ultrawide_hud_overview.jpg)

### 2. Modern Controller Icons (PlayStation 5 DualSense & Xbox Series X|S)
![PlayStation 5 DualSense HD Icons](docs/screenshots/02_ps5_dualsense_icons.jpg)

### 3. HD Solid-Filled Reticles
| Circle Crosshair (HD) | Minimalist Filled (HD) | Center Dot Only (HD) |
| :---: | :---: | :---: |
| ![Circle Crosshair HD](docs/screenshots/03_reticle_circle_crosshair.jpg) | ![Minimalist Filled HD](docs/screenshots/04_reticle_minimalist_filled.jpg) | ![Center Dot HD](docs/screenshots/05_reticle_center_dot.jpg) |

### 4. Gameplay FOV Multiplier (`0.75x` vs `1.40x`)
| Narrow FOV (`0.75x`) | Wide FOV (`1.40x`) |
| :---: | :---: |
| ![FOV 0.75x](docs/screenshots/06_fov_comparison_075x.jpg) | ![FOV 1.40x](docs/screenshots/07_fov_comparison_140x.jpg) |

### 5. Granular HUD Scaling & Ultrawide Anchoring
| Global HUD `50%` | Global HUD `150%` |
| :---: | :---: |
| ![HUD 50%](docs/screenshots/08_hud_scale_50pct.jpg) | ![HUD 150%](docs/screenshots/09_hud_scale_150pct.jpg) |

![HUD Anchoring Centered Safe Zone](docs/screenshots/10_hud_anchoring_centered.jpg)

### 6. Independent Subtitle Scaling (`200%` vs `50%` + Xbox Prompts)
| Subtitles `200%` | Subtitles `50%` (Xbox Series Prompts) |
| :---: | :---: |
| ![Subtitles 200%](docs/screenshots/11_subtitles_200pct.jpg) | ![Subtitles 50%](docs/screenshots/12_subtitles_50pct_xbox.jpg) |

---

## Installation

1. Download **`BlacklistModernHUD_v1.0.0.zip`** from the [Releases](../../releases) page.
2. Extract all files into your game's `src\SYSTEM\` folder (where `Blacklist_DX11_game.exe` is located):
   ```text
   <Game Directory>\Tom Clancy's Splinter Cell Blacklist\src\SYSTEM\
   ```
   You should have `version.dll`, `BlacklistModernHUD.ini`, and the `BlacklistModernHUD\` folder inside `src\SYSTEM\`.
3. Launch the game normally and press **`HOME`** in-game to customize any option live.

### Uninstallation (Play Vanilla Anytime)
- Temporarily rename or delete `version.dll` from `src\SYSTEM\`, or run `uninstall_mod.bat`. No `.umd` game files are ever altered.

---

## Building from Source (Windows x86)

- **Requirements:** Visual Studio 2022 (Desktop C++ workload + Windows SDK) and CMake/Ninja.
- Run `build.bat` (builds `build\version.dll` and copies to `dist\version.dll`).
- Run `install_mod.bat` to deploy to Steam's `src\SYSTEM\` directory.

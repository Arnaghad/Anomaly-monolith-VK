# Anomaly-Monolith-VK

**Anomaly-Monolith-VK** is a fork of [themrdemonized/xray-monolith](https://github.com/themrdemonized/xray-monolith) for **S.T.A.L.K.E.R. Anomaly 1.5.3**, modernized around **C++23**, **CMake + Ninja**, **SDL3**, a native **Vulkan 1.4 (`-r5`) renderer**, **native Linux x64 execution**, **Bullet3 physics**, and **LuaJIT 2.1 GC64**.

---

## Key Features

### Monolith Launcher for Linux and Windows

The [Rust launcher](launcher/README.md) supports Ukrainian and English, light and dark themes, and the system appearance. It manages display and startup settings, mod profiles, ZIP and folder imports, priority ordering and file conflicts. It launches the selected profile through X-Ray's `-fsltx` option and leaves the installed `gamedata/` intact. Use **Create shortcut** or `--shortcut` to add a desktop shortcut with the Anomaly icon.

### Vulkan 1.4 Renderer (`-r5`)
- **Pure Vulkan 1.4 RHI (`src/Layers/xrRender_VK/`):** Built on `synchronization2`, `dynamicRendering`, bindless 2D textures (`MAX_BINDLESS_2D = 8192`, Set 3), a 32/16 MiB slab GPU memory suballocator, and submit-serial deferred resource cleanup — with zero DX11/DXVK device creation when running `-r5`.
- **Pipelined Dedicated Render Thread:** `r5_render_thread 1` (enabled by default; disable with `-no-render-thread`) overlaps `Main Thread (Sim N+1)` with a P-core-pinned `Render Thread (Frame N)` via a double-buffered `vk_world_frame_snapshot` and deferred `vk_ui_command_list`.
- **Multithreaded & GPU-Driven Submission:** Parallel secondary command buffer recording (`vk_secondary_recorder`), static level `mega_vb`/`mega_ib` with Multi-Draw Indirect (`vkCmdDrawIndexedIndirect`), GPU-driven sun shadow frustum culling (`vkCmdDrawIndexedIndirectCount`), and parallel `vk_game_scene::cull_level`.
- **Lighting, Shadows & Materials:** Clustered Forward+ light culling (`32×18×16` compute), static/dynamic local shadow split with an LRU shadow atlas and 3×3 PCF, 4-layer splat terrain blending, POM, Pre-Integrated Skin/Mutant SSS, Anisotropic GGX BRDF, GPU compute skinning (128-bone visibility + runtime progressive LOD), compute detail grass (`level.details` v3/v4 + `.dm`), soft particles, and bone-attached dynamic wallmarks.
- **Post-Processing & UI:** GTAO with bilateral blur, volumetric lights, sunshafts, bloom, TAA (Halton jitter + 3×3 neighborhood clamp), True PiP / 3DSS optic render target, Beef NVG modes, `.ppe` effects, `render_r4_combine2`, plus native Vulkan 2D UI, ImGui, and video playback.
- **Runtime Shader Pipeline:** HLSL-to-SPIR-V compilation via DXC (`dxcompiler.dll` / `libdxcompiler.so`), `SPIRV-Reflect` reflection, and persistent `XSPV` disk shader caching.

### Native Linux x64 & Platform Abstraction Layer (PAL)
- **PAL (`src/xrCore/pal/`):** OS-neutral implementations for clocks, synchronization, memory-mapped files, diagnostics, thread affinity, case-insensitive VFS path resolution, and `native_surface_handle` decoupling.
- **SDL3 Backend (`src/xrEngine/`):** Replaces DirectInput 8 and the raw Win32 message loop (`XRAY_USE_SDL3=ON`) on both Linux and Windows.
- **Native Linux Launcher (`AnomalyVK`):** Launches `bin/xrEngine -r5` directly from the Anomaly 1.5.3 root directory and prepends `bin/` to `LD_LIBRARY_PATH` for bundled runtime libraries.

### Windows x64 R1–R5 Builds & Custom Launcher
- **MinGW-w64 GCC + CMake + Full LTO:** Cross-compiles cleanly from Linux to Windows x64 (`-march=x86-64-v3` with GCC PR 54412 unaligned vector-move safety, plus baseline x64 presets).
- **Full Renderer Matrix (`XRAY_BUILD_LEGACY_R1_R3=ON`):** Builds pure-DX11 `xrEngine.exe` (R4) and standalone `xrEngine_R5.exe` (Vulkan R5) alongside standalone `xrEngine_R1.exe` (DX8), `xrEngine_R2.exe` (DX9), and `xrEngine_R3.exe` (DX10).
- **Unified R4+R5 Executable (`XRAY_BUILD_COMBINED_R4_R5=ON`, default on Windows MinGW):** Builds a single Windows `xrEngine.exe` sharing the neutral `xrRender_common` ABI with DX11 (`-r4`) and delay-loaded Vulkan 1.4 (`-r5`) — zero Vulkan loader calls in `-r4` mode and no duplicate `xrEngine_R5.exe`. Standalone R5-only (`windows-x64-cross-r5-release`), R4-only (`XRAY_BUILD_VULKAN_RHI=OFF`), and separate rollback (`-DXRAY_BUILD_COMBINED_R4_R5=OFF`) builds remain available.
- **Monolith Launcher (`monolith-launcher.exe`)** selects Vulkan (R5) or an installed DirectX 8–11 renderer and manages mod profiles.

### Co-op Multiplayer (xrRazom)
- **Single Unified Executable with Runtime Toggles (`src/xrGame/xrRazom/`):** Co-op architecture, wire protocol, and gameplay synchronization ported from **[Riabkov/xray-monolith-xrRazom](https://github.com/Riabkov/xray-monolith-xrRazom)** (`da09260697f879a6cd72e34c168e12fcc55a18cd`). Configure via in-game **Options → Co-op** or console (`xrr_online`, `xrr_steam`, `xrr_host_steam`, `xrr_max_players` 2–8, `xrr_lan_port`, HUD toggles); zero sockets are opened when online mode is off.
- **Dual Transport (LAN UDP + Dynamic Steamworks):** Direct LAN UDP powered by Valve **GameNetworkingSockets v1.5.1** (protobuf v3.21.12), plus optional dynamic loading of the **Steamworks SDK (`AppID 41700`, Call of Pripyat)** at runtime with no hard dependency on `libsteam_api.so` / `steam_api64.dll`.
- **Universal Player Identity & Cross-Platform Play:** Peer persistence (`<save>.xrr_peers` v20) matches by `player_id` first (`SteamID64` or persistent `lan_id`) with safe nickname fallback and cross-Steam-account hijack protection. Tested bidirectionally between Linux and Windows (`xrr_gns_transport_smoke`, `xrr_lan_session_smoke --session`, and content fingerprint parity).

### Engine, Physics, Scripting & Localization
- **Bullet3 Physics (`src/3rd party/bullet3/`, `src/xrPhysics/bullet/`):** Integrated Bullet3 world, collision/BVH contracts, and island solver.
- **LuaJIT 2.1 GC64:** Upgraded LuaJIT runtime with automatic `.scop` save migration (`src/3rd party/lua-extensions/scop_save_migrator.*`).
- **Engine CPU/Memory Optimizations:** Lock-free thread-local slab allocator (`XRAY_USE_MIMALLOC=OFF`), asynchronous `CHOM::MT_RENDER`, staged OpenAL streaming, AI vision raycast caching, and smoothed `CSheduler` / parallel Lua GC pacing.
- **Ukrainian Localization & De-russification:** Keeps `eng` and `ukr` localization (`rus` removed), with `tools/integrate_ua_localization.py` for integrating Ukrainian configs, audio, and textures.

---

## Repository Structure

| Path | Description |
| :--- | :--- |
| `src/xrCore/pal/` | Cross-platform PAL (Linux/Windows clock, sync, mmap, case-insensitive paths, diagnostics) |
| `src/xrEngine/` | Engine loop, SDL3 window/input backend, renderer selection, console & profiling |
| `src/Layers/xrRender_common/` | Neutral static library shared by R4 and R5 (visuals, skeletons, particles, HOM, console) |
| `src/Layers/xrRender_VK/` | Standalone Vulkan 1.4 RHI, scene/OGF/level renderer, shadows, materials, effects, post-process, UI |
| `src/Layers/xrRender_R5/` | Standalone Vulkan integration (`IRender_interface` for `-r5`) on both Linux and Windows |
| `src/Layers/xrRenderPC_R4/` | Direct3D 11 renderer for `-r4` |
| `src/Layers/xrRenderPC_R1..R3/` | Legacy DX8/DX9/DX10 renderers ported to CMake/MinGW |
| `src/xrPhysics/bullet/` | Bullet3 physics world, material matrix, and BVH integration |
| `src/xrGame/xrRazom/` | Co-op multiplayer module ported from `Riabkov/xray-monolith-xrRazom` (GNS LAN, dynamic Steamworks, sync, avatars) |
| `src/launcher/` | Linux wrapper (`AnomalyVK`), launcher resources and legacy Win32 source |
| `launcher/` | Cross-platform Rust GUI, profile storage and mod organizer |
| `gamedata/` | Engine overlay scripts, configs (`eng`/`ukr`), and shaders required by the modded engine |
| `tests/` | Contract and smoke tests (H0–H5 PAL, Vulkan RHI, skinning, shadows, physics, LuaJIT GC64, launcher) |
| `tools/` | Staging script (`stage_anomaly_dir.sh`) and Ukrainian localization integrator (`integrate_ua_localization.py`) |
| `docs/` | Architecture audits, Vulkan R5 optimization plans, GTAO, Bullet3, and launcher design docs |

---

## Building from Source

### Prerequisites
- **Linux host:** GCC (C++23), CMake ≥ 3.28, Ninja, Vulkan headers/loader, SDL3, ICU, OpenAL Soft, libvorbis/libogg, libjpeg, and `libdxcompiler.so` (DXC).
- **Windows cross-compilation from Linux:** `mingw64-gcc-c++` toolchain (`/usr/share/mingw/toolchain-mingw64.cmake`) and MinGW-w64 libraries (`SDL3`, `icu`, `libvorbis`, `libogg`, `libjpeg`, plus `dxcompiler.dll` at runtime).
- **Monolith Launcher** requires Rust 1.89 or newer and Cargo. Install the `x86_64-pc-windows-gnu` target for the Windows packaging script.

### CMake Presets

| Preset | Target | Description |
| :--- | :--- | :--- |
| `linux-x64-release` | Linux x64 | Full native engine (`xrEngine`, `AnomalyVK`) with Vulkan 1.4 (`-r5`) and LTO |
| `linux-x64-pal-release` / `linux-x64-pal-debug` | Linux x64 | PAL, Vulkan RHI, Bullet3, and LuaJIT contract test suite |
| `windows-x64-cross-release` | Windows x64 | Unified `xrEngine.exe` (DX11 R4 + delay-loaded Vulkan 1.4 R5, `x86-64-v3`, LTO) |
| `windows-x64-cross-r5-release` | Windows x64 | Standalone Vulkan R5 `xrEngine_R5.exe` only |
| `windows-x64-cross-legacy-release` | Windows x64 | Full R1–R5 `x86-64-v3` + Vulkan |
| `windows-x64-cross-legacy-baseline` | Windows x64 | Baseline x64 R1–R4 (no AVX2/V3, no Vulkan) |
| `windows-x64-release` / `windows-x64-debug` | Windows x64 | Native Windows MinGW-w64 GCC + Ninja builds |
| `windows-x64-xrrazom-release` | Windows x64 | Native R4/R5 build with xrRazom and loopback transport tests |

### Native Windows with MSYS2

Use the MINGW64 environment with GCC, CMake, Ninja, Python 3, SDL3, Vulkan, ICU, libjpeg, libogg and libvorbis. The packaging test also uses MSYS2 Bash and coreutils. The xrRazom preset looks for installed GameNetworkingSockets and Protobuf packages under `build/xrr-deps/gns-win` and `build/xrr-deps/protobuf-win`. Use `-DXRAY_ANOMALY_DIR=C:/path/to/Anomaly` at configure time to override the test data directory.

```bash
cmake --preset windows-x64-xrrazom-release
cmake --build --preset windows-x64-xrrazom-release
ctest --preset windows-x64-xrrazom-release --output-on-failure
```

Keep the build's `bin/` and `tools/` directories together when staging on Windows. The localization script uses `tools/xray_stage_lzo.dll` to read compressed archives. Only the game runtime DLLs are copied to the distribution. Use a separate target directory because staging replaces its `bin/` contents.

### Portable release builds

The staging script checks project executables for embedded checkout paths and checks the source `fsgame.ltx` for absolute game directories. Keep game directories relative to `$fs_root$`. CMake remaps source names in GCC and Clang diagnostics. When building GameNetworkingSockets and Protobuf separately, pass `-ffile-prefix-map=<absolute-source-directory>/=` in both `CMAKE_C_FLAGS` and `CMAKE_CXX_FLAGS` for each library. Rebuild stale static archives before linking the engine. Stripping debug symbols alone leaves assertion strings intact.

The Linux cross preset searches the host MinGW installation for `toolchain-mingw64.cmake`. Set `XRAY_MINGW_TOOLCHAIN` to choose another file.

### Example Build Commands

```bash
# Native Linux full engine + launcher
cmake --preset linux-x64-release
cmake --build --preset linux-x64-release --target xrEngine AnomalyVK

# Linux PAL / Vulkan / Physics contract tests
cmake --preset linux-x64-pal-release
cmake --build --preset linux-x64-pal-release
ctest --preset linux-x64-pal-release --output-on-failure

# Cross-compile Windows x64 (R1–R5 AVX2/V3)
cmake --preset windows-x64-cross-legacy-release
cmake --build --preset windows-x64-cross-legacy-release --target xrEngine xrEngine_R5 xrEngine_R1 xrEngine_R2 xrEngine_R3

# Cross-compile Windows x64 baseline (R1–R4 non-AVX)
cmake --preset windows-x64-cross-legacy-baseline
cmake --build --preset windows-x64-cross-legacy-baseline --target xrEngine xrEngine_R1 xrEngine_R2 xrEngine_R3
```

---

## Staging & Running with S.T.A.L.K.E.R. Anomaly 1.5.3

This repository contains **only engine source code, tools, and the minimal engine `gamedata/` overlay** — it does not include copyrighted `db/` game archives. You need an existing installation of **S.T.A.L.K.E.R. Anomaly 1.5.3**.

The shared `gamedata/` overlay includes **Shell Particles Redone 1.69 by SoulCrystal** (Vanilla and Vanilla+). The Anomaly 1.5.3 configuration assigns .45 ACP to `wpn_usp` and 9x19 to `wpn_usp_match`. The optional Accurate and Deagle modules are disabled.

Use `tools/stage_anomaly_dir.sh` to assemble or update a playable directory:

```bash
# Stage native Linux build
./tools/stage_anomaly_dir.sh --platform linux --target /path/to/Anomaly-Monolith-VK-Linux --source-anomaly /path/to/Anomaly

# Stage Windows R4/R5 with the original DX8–10 binaries and the Rust launcher
./tools/build_monolith_launcher.sh windows
./tools/stage_anomaly_dir.sh --platform windows --target /path/to/Anomaly-Monolith-VK-Windows --source-anomaly /path/to/Anomaly

# Native MSYS2 example using an explicit build directory
bash tools/stage_anomaly_dir.sh --platform windows --win-bin-dir build/windows-x64-xrrazom-release/bin \
    --source-anomaly C:/Games/Anomaly --target C:/Games/Anomaly-Windows-Test
```

### Launching
- **Mod organizer (Linux and Windows)** — Windows staging installs the Rust launcher by default and removes the old Win32 executable. Use `--rust-launcher <path>` to override the Windows binary or include the optional Linux GUI. See the [launcher guide](launcher/README.md).
- **Linux (native Vulkan R5):**
  ```bash
  ./AnomalyVK
  ```
- **Windows / Wine / Proton:**
  Run `monolith-launcher.exe` and select **Vulkan (R5)** or **DirectX 8–11**, or launch `bin/AnomalyVK.exe -r5` directly.

### Useful CLI Flags & Console Variables
- `-r5` / `renderer renderer_r5` — Select the native Vulkan 1.4 renderer
- `r5_render_thread 1|0` (or CLI `-no-render-thread`) — Toggle the dedicated Vulkan Render Thread
- `r5_perf_hud 0..2` — On-screen Vulkan R5 frame timing & profiler overlay

---

## Documentation

- [Shared R4/R5 ABI & Delay-Loaded Vulkan Plan](docs/r4_r5_shared_abi_plan.md)
- [R5 Performance Architecture & Benchmark Log](docs/r5_performance_architecture_plan.md)
- [xrRazom Co-op Integration Plan](docs/xrrazom_integration_plan.md)
- [Vulkan R5 Fixes & Parity Notes](docs/vk_r5_fixes_plan.md)
- [Vulkan R5 GTAO Plan](docs/vk_r5_gtao_plan.md)
- [Bullet3 Physics Integration Plan (H5)](docs/h5_physics_bullet_plan.md)
- [Custom Anomaly Launcher Design](docs/anomaly_launcher_plan.md)
- [R1/R2/R3 CMake & MinGW Port Plan](r1_r2_r3_cmake_mingw_port_plan.md)

---

## Credits & License

- Upstream engine patches and modded-exes base: **[themrdemonized/xray-monolith](https://github.com/themrdemonized/xray-monolith)**
- Co-op multiplayer (`xrRazom`) architecture, protocol, and gameplay synchronization ported from **[Riabkov/xray-monolith-xrRazom](https://github.com/Riabkov/xray-monolith-xrRazom)** (revision `da09260697f879a6cd72e34c168e12fcc55a18cd`), using Valve **GameNetworkingSockets v1.5.1** and **Protocol Buffers v3.21.12** (see [NOTICE.txt](NOTICE.txt)).
- Built upon the work of **S.T.A.L.K.E.R. Anomaly**, **OpenXRay**, **IX-Ray**, and **Call of Chernobyl** communities.
- Based on the **X-Ray 1.6 Engine** originally developed by **GSC Game World**. Any use and modification of this engine is permitted for **non-commercial use only** (see [License.txt](License.txt)).

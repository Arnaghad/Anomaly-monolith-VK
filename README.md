# Anomaly-Monolith-VK

**Anomaly-Monolith-VK** is a fork of [themrdemonized/xray-monolith](https://github.com/themrdemonized/xray-monolith) for **S.T.A.L.K.E.R. Anomaly 1.5.3**, modernized around **C++23**, **CMake + Ninja**, **SDL3**, a native **Vulkan 1.4 (`-r5`) renderer**, **native Linux x64 execution**, **Bullet3 physics**, and **LuaJIT 2.1 GC64**.

---

## Key Features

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
- **Full Renderer Matrix (`XRAY_BUILD_LEGACY_R1_R3=ON`):** Builds `xrEngine.exe` (Vulkan R5 + DX11 R4) alongside standalone `xrEngine_R1.exe` (DX8), `xrEngine_R2.exe` (DX9), and `xrEngine_R3.exe` (DX10).
- **Custom Win32 Launcher (`AnomalyLauncher.exe`):** Supports Vulkan (R5), DirectX 8–11, AVX selection, and Render Thread configuration.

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
| `src/Layers/xrRender_VK/` | Standalone Vulkan 1.4 RHI, scene/OGF/level renderer, shadows, materials, effects, post-process, UI |
| `src/Layers/xrRender_R5/` | Vulkan integration (`IRender_interface` for `-r5`), native Linux renderer and Windows bridge |
| `src/Layers/xrRenderPC_R4/` | Direct3D 11 renderer for `-r4` |
| `src/Layers/xrRenderPC_R1..R3/` | Legacy DX8/DX9/DX10 renderers ported to CMake/MinGW |
| `src/xrPhysics/bullet/` | Bullet3 physics world, material matrix, and BVH integration |
| `src/launcher/` | Native Windows (`AnomalyLauncher.exe`) and Linux (`AnomalyVK`) launchers |
| `gamedata/` | Engine overlay scripts, configs (`eng`/`ukr`), and shaders required by the modded engine |
| `tests/` | Contract and smoke tests (H0–H5 PAL, Vulkan RHI, skinning, shadows, physics, LuaJIT GC64, launcher) |
| `tools/` | Staging script (`stage_anomaly_dir.sh`) and Ukrainian localization integrator (`integrate_ua_localization.py`) |
| `docs/` | Architecture audits, Vulkan R5 optimization plans, GTAO, Bullet3, and launcher design docs |

---

## Building from Source

### Prerequisites
- **Linux host:** GCC (C++23), CMake ≥ 3.28, Ninja, Vulkan headers/loader, SDL3, ICU, OpenAL Soft, libvorbis/libogg, libjpeg, and `libdxcompiler.so` (DXC).
- **Windows cross-compilation from Linux:** `mingw64-gcc-c++` toolchain (`/usr/share/mingw/toolchain-mingw64.cmake`) and MinGW-w64 libraries (`SDL3`, `icu`, `libvorbis`, `libogg`, `libjpeg`, plus `dxcompiler.dll` at runtime).

### CMake Presets

| Preset | Target | Description |
| :--- | :--- | :--- |
| `linux-x64-release` | Linux x64 | Full native engine (`xrEngine`, `AnomalyVK`) with Vulkan 1.4 (`-r5`) and LTO |
| `linux-x64-pal-release` / `linux-x64-pal-debug` | Linux x64 | PAL, Vulkan RHI, Bullet3, and LuaJIT contract test suite |
| `windows-x64-cross-release` | Windows x64 | Cross-compiled R4 (DX11) + R5 (Vulkan) `xrEngine.exe` (`x86-64-v3`, LTO) |
| `windows-x64-cross-r5-release` | Windows x64 | Standalone Vulkan R5 `xrEngine.exe` |
| `windows-x64-cross-legacy-release` | Windows x64 | Full R1–R5 `x86-64-v3` + Vulkan + `AnomalyLauncher.exe` |
| `windows-x64-cross-legacy-baseline` | Windows x64 | Baseline x64 R1–R4 (no AVX2/V3, no Vulkan) |
| `windows-x64-release` / `windows-x64-debug` | Windows x64 | Native Windows MinGW-w64 GCC + Ninja builds |

### Example Build Commands

```bash
# Native Linux full engine + launcher
cmake --preset linux-x64-release
cmake --build --preset linux-x64-release --target xrEngine AnomalyVK

# Linux PAL / Vulkan / Physics contract tests
cmake --preset linux-x64-pal-release
cmake --build --preset linux-x64-pal-release
ctest --preset linux-x64-pal-release --output-on-failure

# Cross-compile Windows x64 (R1–R5 AVX2/V3 + Launcher)
cmake --preset windows-x64-cross-legacy-release
cmake --build --preset windows-x64-cross-legacy-release --target xrEngine xrEngine_R1 xrEngine_R2 xrEngine_R3 AnomalyLauncher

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

# Stage Windows build (includes Monolith R1–R5 EXEs, DLLs, and AnomalyLauncher.exe)
./tools/stage_anomaly_dir.sh --platform windows --target /path/to/Anomaly-Monolith-VK-Windows --source-anomaly /path/to/Anomaly
```

### Launching
- **Linux (native Vulkan R5):**
  ```bash
  ./AnomalyVK
  ```
- **Windows / Wine / Proton:**
  Run `AnomalyLauncher.exe` and select **Vulkan (R5)** or **DirectX 8–11**, or launch `bin/AnomalyVK.exe -r5` directly.

### Useful CLI Flags & Console Variables
- `-r5` / `renderer renderer_r5` — Select the native Vulkan 1.4 renderer
- `r5_render_thread 1|0` (or CLI `-no-render-thread`) — Toggle the dedicated Vulkan Render Thread
- `r5_perf_hud 0..2` — On-screen Vulkan R5 frame timing & profiler overlay

---

## Documentation

- [R5 Performance Architecture & Benchmark Log](docs/r5_performance_architecture_plan.md)
- [Vulkan R5 Fixes & Parity Notes](docs/vk_r5_fixes_plan.md)
- [Vulkan R5 GTAO Plan](docs/vk_r5_gtao_plan.md)
- [Bullet3 Physics Integration Plan (H5)](docs/h5_physics_bullet_plan.md)
- [Custom Anomaly Launcher Design](docs/anomaly_launcher_plan.md)
- [R1/R2/R3 CMake & MinGW Port Plan](r1_r2_r3_cmake_mingw_port_plan.md)

---

## Credits & License

- Upstream engine patches and modded-exes base: **[themrdemonized/xray-monolith](https://github.com/themrdemonized/xray-monolith)**
- Built upon the work of **S.T.A.L.K.E.R. Anomaly**, **OpenXRay**, **IX-Ray**, and **Call of Chernobyl** communities.
- Based on the **X-Ray 1.6 Engine** originally developed by **GSC Game World**. Any use and modification of this engine is permitted for **non-commercial use only** (see [License.txt](License.txt)).

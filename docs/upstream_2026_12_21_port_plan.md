# План перенесення змін з upstream xray-monolith (до релізу 2026.12.21)

## База порівняння

- **Точка відгалуження нашої гілки (`feat/xrrazom-lan`):** `6d548b35` (`2026.11.22`, Fix #872).
- **Цільовий реліз upstream:** [2026.12.21](https://github.com/themrdemonized/xray-monolith/releases/tag/2026.12.21) (`1ff278a7`), включно зі змінами релізів `2026.11.27` та `2026.12.19`.
- **Цільовий контур Monolith-VK:** C++23, CMake + Ninja, SDL3, нативний Linux PAL + Vulkan 1.4 (`-r5`), Windows MinGW-w64 (`-r5` + `-r4` / опційно R1–R3), Bullet3, LuaJIT 2.1 GC64, кооператив `xrRazom` (`-mvk.28`).

## Уже перенесено (пропустити)

| Статус | PR / Коміт upstream | Опис | Наш коміт |
|---|---|---|---|
| [x] | [#861](https://github.com/themrdemonized/xray-monolith/pull/861), [#875](https://github.com/themrdemonized/xray-monolith/pull/875) | `NET_Packet` захист від переповнення 16 КБ і повна ширина Win64-хендла в `lfs.dir` | `d83d5b5` |
| [x] | [#893](https://github.com/themrdemonized/xray-monolith/pull/893) | `CActor_OnChangedSlot` викликається лише для локального актора (3DSS stutter) | `1f85334` |
| [x] | `2026.11.27` | Гарантований порядок спавну/видалення `Actor → Parent → Child` | `f3cf50c` |
| [x] | [#879](https://github.com/themrdemonized/xray-monolith/pull/879) (частково) | Join prefetch-потоку моделей перед очищенням рівня | `7235541` |

---

## Етап 1 (Пріоритет 1): Краші, безпека пам'яті та кооперативна стабільність

| Статус | PR / Коміт | Суть | Файли (обсяг) | Ризики / примітки для Monolith-VK |
|---|---|---|---|---|
| [x] | [#936](https://github.com/themrdemonized/xray-monolith/pull/936) (*Riabkov*) | `set_bone_visible` — збереження валідності `physics_shell` і видимості кісток аддонів при перебудові оболонки | `script_game_object.cpp`, `iphysics_scripted.h`, `physics_scripted.{h,cpp}` (`+46/-5`) | Прямий фікс від автора `xrRazom`; перевірити з `h5_physics_bullet_parity_contract`. |
| [x] | [#890](https://github.com/themrdemonized/xray-monolith/pull/890) (*vacwave*) | Пакет фіксів крашів (зміна команди NPC, аномалії при завантаженні, script glows, звуки, фізичні контакти) | 9 файлів у `xrGame`/`xrPhysics`: `CustomZone.cpp`, `Entity.cpp`, `agent_member_manager.cpp`, `ai_stalker.cpp`, `group_hierarchy_holder.{h,cpp}`, `script_light_inline.h`, `BlockAllocator.h`, … (`+36/-18`) | Перевірити сумісність із Bullet3 та `xrRazom` AI-хуками. (`CustomZone.cpp` вже мав захист.) |
| [x] | [#937](https://github.com/themrdemonized/xray-monolith/pull/937) (*nltp-ashes*) | Use-after-free у `CUISequencer` при пересилці вводу | `IInputReceiver.h`, `Xr_input.cpp`, `xr_input.h`, `Level.cpp`, `level_script.cpp`, `UIGameTutorial.{h,cpp}` (`+131/-56`) | Оновлено обидві гілки (`XRAY_USE_SDL3` і DirectInput) у `Xr_input.cpp`. |
| [x] | [#859](https://github.com/themrdemonized/xray-monolith/pull/859) (*noisethanks*) | Занулення хвостової пам'яті `realloc` після in-place shrink | `src/xrCore/xrMemory_subst_msvc.cpp` (`+6/-0`) | Додано у гілку `XRAY_USE_MIMALLOC` (`fast_realloc` вже відстежує `requested_size`). |
| [x] | [#860](https://github.com/themrdemonized/xray-monolith/pull/860) (*noisethanks*) | Помилка в `lmarshal` при битому байткоді збереженої функції | `src/3rd party/lua-extensions/lmarshal.c` (`+5/-1`) | Уже було реалізовано у нашому `lmarshal.c`. |
| [x] | [#927](https://github.com/themrdemonized/xray-monolith/pull/927) (*DissidentEast*) | Хешування `shared_str` за вмістом (не адресою) у `smart_cover` | `src/xrGame/vertex_manager_hash_fixed.h` | У нашому форку централізовано в `vertex_manager_hash_fixed.h`. |
| [x] | [#844](https://github.com/themrdemonized/xray-monolith/pull/844) (*lulnope*) | Фікс провалювання предметів під геометрію рівня | `GameObject.cpp`, `console_commands.cpp` (`+151/-3`) | Пройшов `h5_physics_bullet_parity_contract`. |
| [x] | [#915](https://github.com/themrdemonized/xray-monolith/pull/915) (*vacwave*) | Незалежність ефектів артефактів і костюмів від FPS | `src/xrGame/Actor.cpp` (`+4/-10`) | Уже було реалізовано у нашому `Actor.cpp`. |
| [x] | [#916](https://github.com/themrdemonized/xray-monolith/pull/916) (*vacwave*) | Логування й пропуск битих аудіофайлів у `-prefetch_sounds` замість крашу | `SoundRender_Core_SourceManager.cpp`, `SoundRender_Source.h`, `SoundRender_Source_loader.cpp` (`+34/-7`) | Пройшов `h0_layer2_smoke`. |
| [x] | [#879](https://github.com/themrdemonized/xray-monolith/pull/879) (*jgorset*) | Аудит і перенесення решти 2 гонок навколо spawn prefetch-потоку | `aaaa_script_fixes_mp.script`, `ModelPool.{h,cpp}`, `Level.cpp` (`+93/-26`) | `ModelPool` переведено на `thread_local` зі збереженням `m_pool_cs`; у `aaaa_script_fixes_mp.script` додано guard для `next()`; `Level.cpp` уже покрито `7235541`. |
| [x] | [`e72dc440`](https://github.com/themrdemonized/xray-monolith/commit/e72dc440) + [`6032a001`](https://github.com/themrdemonized/xray-monolith/commit/6032a001) (`2026.12.21`) | Фікс `db.OnlineStalkers` (актор і колбеки спавну) | `gamedata/scripts/aaaa_script_fixes_mp.script` | Додано з перевіркою `obj:id() ~= AC_ID`. |
| [x] | [#885](https://github.com/themrdemonized/xray-monolith/pull/885) (*TheLostInPlace*) | Стабільність `spawn overlays`, `smart covers`, `patrol points`, `alife:spawn_id(-1)` | 16 файлів: `alife_simulator_base.cpp`, `alife_spawn_registry.*`, `xr_trims.cpp`, `docs/spawn_overlays.md`, … (`+626/-124`) | ALife/id_generator/xrServer частини вже були в коді; застосовано решту (`spawn_overlays`, `spawn_templates`, `patrol_point`, `Smartcovers`, `xr_trims`, docs), виправлено регістр інклуда `Alife_Smartcovers.h`. |

---

## Етап 2 (Пріоритет 2): Продуктивність (кросплатформені оптимізації)

| Статус | PR / Коміт | Суть | Файли (обсяг) | Ризики / примітки для Monolith-VK |
|---|---|---|---|---|
| [x] | [#895](https://github.com/themrdemonized/xray-monolith/pull/895) (*asuparabekon*) | Фікс одиниць бюджету часу A-Life switch scan | `src/xrGame/alife_update_manager.cpp` (`+2/-1`) | Уже було реалізовано у нашому `alife_update_manager.cpp`. |
| [x] | [#856](https://github.com/themrdemonized/xray-monolith/pull/856) (*vacwave*) | `scheduled_time_limit` для обмеження часу A-Life за кадр | `alife_schedule_registry{,_inline}.h`, `alife_update_manager.{h,cpp}`, `alife_simulator_script.cpp`, `lua_help_ex.script`, `ltx_help_ex.script` (`+63/-5`) | Застосовано чисто; пройшов `xrr_world_rows_contract`. |
| [x] | [#903](https://github.com/themrdemonized/xray-monolith/pull/903) (*vacwave*) | Усунення фрізу спавну NPC від пошуку HUD-моушнів | `src/Layers/xrRender/SkeletonAnimated.{h,cpp}` (`+63/-0`) | Застосовано чисто; пройшов `h3_vk_gpu_skinning_128bones_contract`. *(Не брали #919 — відкочено в #943.)* |
| [x] | [#918](https://github.com/themrdemonized/xray-monolith/pull/918) (*vacwave*) | Кеш і прелоад профілів персонажів для прискорення спавну NPC | 9 файлів: `Xr_ini.cpp`, `alife_object.cpp`, `alife_simulator.cpp`, `alife_trader_abstract.cpp`, `specific_character.{h,cpp}`, `xml_str_id_loader.h`, … (`+84/-31`) | Замінено `&IReader(...)` на локальний `IReader` для GCC C++23 у `specific_character.cpp` та `alife_object.cpp`. |
| [x] | [#889](https://github.com/themrdemonized/xray-monolith/pull/889) (*vacwave*) | Швидше завантаження XML | 8 файлів + `tests/h0_layer1_smoke.cpp` (`+41/-30`) | Оновлено stub `bool XMLLuaCallback(...)` у `h0_layer1_smoke.cpp`; пройшов `h0_layer1_smoke`. |
| [x] | [#901](https://github.com/themrdemonized/xray-monolith/pull/901) + [#908](https://github.com/themrdemonized/xray-monolith/pull/908) (*vacwave* / *TheLostInPlace*) | Швидші колбеки `axr_main` і `_g_patches` (`_g.script` завантажується раз, `IsWeapon` не алокує таблицю на виклик) | `gamedata/scripts/axr_main.script` (`+113/-16`), `gamedata/scripts/_g_patches.script` (`+10/-10`) | Синтаксис перевірено `luajit -bl`; пройшли `xrr_*_contract.lua`. |
| [x] | [#853](https://github.com/themrdemonized/xray-monolith/pull/853) (*DissidentEast*) | Прибрати невикористаний 24 КБ реєстр терейну | `alife_graph_registry.{h,cpp}` (`+0/-12`) | Застосовано чисто. |
| [x] | [#892](https://github.com/themrdemonized/xray-monolith/pull/892) (*vacwave*) | Швидший обхід userdata у GC LuaJIT | `lj_gc.c`, `luajit_rolling.h`, `script_storage.cpp` (`+133/-0`) | Адаптовано під `luajit_rolling.h` (генерація CMake) + GCC `__builtin_prefetch` і `__sync_val_compare_and_swap`; пройшов `h4_luajit_gc64_save_migration_contract`. |
| [x] | [#904](https://github.com/themrdemonized/xray-monolith/pull/904) (*vacwave*) | Швидший старт `FS` (без зайвих пересканувань) | `src/xrCore/LocatorAPI.{h,cpp}` (`+74/-12`) | `FindFirstFileExA` закрито під `#ifdef _WIN32`, Linux PAL збережено; пройшли `h1_vfs_case_insensitive_contract`, `h0_xrcore_smoke`, `xrr_content_fingerprint`. |

---

## Етап 3 (Пріоритет 3): Геймплейні фікси, скрипти та Windows DX-рендери

### 3A. Геймплей і скриптова сумісність

| Статус | PR / Коміт | Суть | Файли (обсяг) | Ризики / примітки для Monolith-VK |
|---|---|---|---|---|
| [x] | [#841](https://github.com/themrdemonized/xray-monolith/pull/841) (*TheLostInPlace*) | Збереження `condition` предметів зі скриптів через сейв/лоад і офлайн | `script_game_object.cpp`, `xrServer_Objects_ALife_Items_script.cpp`, `xrServer_Objects_script.cpp` (`+39/-18`) | Застосовано; пройшов `xrr_world_rows_contract`. |
| [x] | [#942](https://github.com/themrdemonized/xray-monolith/pull/942) (*vacwave*) | Збереження змішаних типів набоїв дробовиків через сейв/лоад | `WeaponShotgun.*`, `WeaponAutomaticShotgun.*`, `xrServer_Objects_ALife_Items.cpp` (`+35/-0`) | Уже було реалізовано у нашому коді (`m_AmmoIDs`). |
| [x] | [#952](https://github.com/themrdemonized/xray-monolith/pull/952) (*damoldavskiy*) + [`ae7cfa8e`](https://github.com/themrdemonized/xray-monolith/commit/ae7cfa8e) | Анімація `reload→idle` при скасуванні перезарядки дробовика (`g_shotgun_finish_shell_on_cancel`) | 9 файлів у `xrGame`, `lua_help_ex.script`, `eng/` + `ukr/ui_mm_modded_exes.xml` (`cp1251`) | Без `rus/` (`h1_source_hygiene_contract` пройдено); `extern int g_shotgun_finish_shell_on_cancel;` додано в `WeaponShotgun.h`. |
| [x] | [#812](https://github.com/themrdemonized/xray-monolith/pull/812) (*TheLostInPlace*) | Фікс звуків глушників на апгрейдах (не нашаровуються) | `HudSound.{h,cpp}`, `WeaponMagazined.cpp` (`+107/-61`) | Збережено фікс деструктора `fdca49c`; у `HudSound.cpp` ітератори переведено на `auto`. |
| [x] | [#783](https://github.com/themrdemonized/xray-monolith/pull/783) (*erepb*) + [`3c55d9fd`](https://github.com/themrdemonized/xray-monolith/commit/3c55d9fd) | NPC використовують останню відому позицію ворога + фікс повторного пошуку шляху сталкерів | 10 + 3 файли у `xrGame` | Застосовано чисто (виправлено `build_level_path(bool separate_compute = false) override;`). |
| [x] | [#902](https://github.com/themrdemonized/xray-monolith/pull/902), [#926](https://github.com/themrdemonized/xray-monolith/pull/926), [#945](https://github.com/themrdemonized/xray-monolith/pull/945), [#951](https://github.com/themrdemonized/xray-monolith/pull/951) (*TheLostInPlace* / *damoldavskiy*) | Фікси scripted attachments (HUD-шейдери, ігнор vanilla attachments) + фізичні хелпери | `xrGame` / `xrRender` | `iRender_Visual::SetHudShaders` закрито під `#ifndef XRAY_NATIVE_R5`; виправлено регістр `GrenadeLauncher.h`; з #951 взято `set_velocity_divisors`/`set_air_resistance` (без Shader Bus v8). |
| [x] | [#880](https://github.com/themrdemonized/xray-monolith/pull/880) (*damiansirbu*) | Біндинг `FS_Path` у Lua (`getFS():append_path` / `get_path`) | `src/xrGame/fs_registrator_script.cpp`, `lua_help_ex.script` (`+17/-7`) | Застосовано чисто. |
| [x] | [#969](https://github.com/themrdemonized/xray-monolith/pull/969) (*damiansirbu*, `2026.12.21`) | Читання довжини NPC-анімації з Lua | `script_game_object{,2,_script2}.*`, `lua_help_ex.script` (`+23/-0`) | Застосовано чисто. |

### 3B. Windows DX-рендери (`-r4`, опційно legacy R1–R3) та CPU affinity

| Статус | PR / Коміт | Суть | Файли (обсяг) | Ризики / примітки для Monolith-VK |
|---|---|---|---|---|
| [x] | [#896](https://github.com/themrdemonized/xray-monolith/pull/896) (*asuparabekon*) | Фікс запису wallmarks за межі VB lock | `SkeletonCustom.{h,cpp}`, `WallmarksEngine.{h,cpp}` (`+47/-29`) | Застосовано чисто; пройшов `h2_vk_grass_effects_weather_contract`. |
| [x] | [#924](https://github.com/themrdemonized/xray-monolith/pull/924) (*TheLostInPlace*) | Звільнення посилання на depth-буфер після 3DSS copy | `src/Layers/xrRenderPC_R4/r4_R_render.cpp` (`+1/-0`) | Застосовано чисто (Windows `-r4`). |
| [x] | [#953](https://github.com/themrdemonized/xray-monolith/pull/953) (*Viktor100500*) + [`2cc4f633`](https://github.com/themrdemonized/xray-monolith/commit/2cc4f633) | Очищення пулу моделей DX11/R2/R3 при зміні карти | `src/Layers/xrRenderPC_R4/r4.cpp` (`+10/-1`) + R2/R3 | Застосовано чисто (Windows `-r4`/`-r3`/`-r2`). |
| [x] | [#899](https://github.com/themrdemonized/xray-monolith/pull/899) (*vacwave*) | Усунення 3DSS ADS stutter від перезавантаження текстур на shader swap | 7 файлів у `xrRender` / `R1..R4` (`+25/-0`) | У `FBasicVisual.cpp` закрито під `#ifndef XRAY_NATIVE_R5`. |
| [x] | [#914](https://github.com/themrdemonized/xray-monolith/pull/914) (*vacwave*) | Швидше завантаження BGRA (`A8R8G8B8`) текстур у DX10/DX11 | `src/Layers/xrRenderDX10/dx10Texture.cpp` (`+29/-2`) | Застосовано чисто (Windows `-r3`/`-r4`). |
| [-] | [#459](https://github.com/themrdemonized/xray-monolith/issues/459) ([`0b57a177`](https://github.com/themrdemonized/xray-monolith/commit/0b57a177)), [#468](https://github.com/themrdemonized/xray-monolith/issues/468) ([`6463405e`](https://github.com/themrdemonized/xray-monolith/commit/6463405e)), [`9ec97643`](https://github.com/themrdemonized/xray-monolith/commit/9ec97643) (`2026.12.21`) | Фікси DX8/DX9 (`LightPPA`, `SkeletonRigid`/`r__dsgraph_build`, `vid_restart` на DX9) | `xrRenderPC_R1`, `xrRender`, `xrRenderPC_R2` | Пропущено: належать до upstream MT R1/R2; наш `SkeletonRigid.cpp` уже публікує `UCalc_Time` із `std::memory_order_release` після `Bone_Calculate`. |
| [-] | [`09619991`](https://github.com/themrdemonized/xray-monolith/commit/09619991) + [`b89aca5b`](https://github.com/themrdemonized/xray-monolith/commit/b89aca5b) (`2026.12.21`) | `HybridDetect` CPU affinity (P-cores / AMD X3D) | `src/3rd party/HybridDetect/`, `cpu_topology.*`, `ttapi.cpp`, `xrCore.cpp` | Пропущено: Win32-only; наш `src/xrCore/pal/os.cpp` уже має кросплатформений `performance_core_affinity_mask()` / `pin_current_thread_to_performance_cores()`. |

---

## Що НЕ переносити (поза обсягом цього плану)

- **Upstream MT (`dev-mt`) і міграція на Visual Studio 2026 / MSBuild** (PR #779, #806, #857, #887, #888, #900, #905, #922, #923, #929, #946) — у нас власний CMake + Linux PAL і власні `r5_render_thread` / `vk_secondary_recorder`.
- **PR #919** — відкочено в upstream у #943 через регресію.
- **Великі DX11-специфічні підсистеми:**
  - IXRay Grass Instancing (`2026.12.19`) — ламає несумісні шейдери трави й вимагає SSS 24 (на `-r5` трава реалізована через Vulkan compute).
  - SSS 24 / `.Peak Volumetric` (#430), DX11 Texture Eviction (#592/#604/#840), HDR10 (#882/#909), Shader Bus v8 (#805/#806), `r2_lights_details` (на `-r5` за потреби реалізується окремо у Vulkan RHI).
- **Великі опційні Lua API без поточного запиту від модів:** #798/#799 (monster surface), #858 (NPC hearing), #874 (EBU R128), #831/#832 (ImPlot / ImGui canvas), #837 (script hand anims), #829 (PDA brightness), #723, #891, #894, #920.

---

## Порядок впровадження та перевірки

1. **Гранулярність:** 1 логічний PR (або тісно пов'язана пара, як `#889 + #918` чи `#942 + #952`) = 1 окремий коміт із посиланням на upstream SHA/PR.
2. **Обов'язкова перевірка після кожного етапу:**
   - Linux збірка та тести:
     ```sh
     cmake --build --preset linux-x64-xrrazom-release
     ctest --preset linux-x64-xrrazom-release --output-on-failure
     ```
     Очікування: **53/53 Passed**.
   - Windows крос-збірка:
     ```sh
     cmake --build --preset windows-x64-cross-xrrazom-release
     ```
     (для Етапу 3B — додатково `windows-x64-cross-legacy-release`).
3. **Точкові регресійні перевірки для ризикових зон:**
   - Після `#860` / `#892`: `h4_luajit_gc64_save_migration_contract`.
   - Після `#904`: `h1_vfs_case_insensitive_contract`, `h0_xrcore_smoke`, `xrr_content_fingerprint`.
   - Після `#936` / `#890` / `#844`: `h5_physics_bullet_parity_contract`.
   - Після `#885` / `#942` / `#841`: `xrr_world_rows_contract`, `xrr_lan_session_smoke`.

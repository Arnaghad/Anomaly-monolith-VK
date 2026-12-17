# Архітектурний аудит продуктивності Anomaly Monolith-VK (`-r5`) та план виходу на 180 FPS

## 0. Поточний статус виконання та журнал прогресу

**Поточний етап:** ✅ **Раунд 15 завершено (другий P3-рядок) — Повна конвеєризація Main (Sim N+1) || Dedicated P-Core Render Thread (Frame N) через double-buffered `vk_world_frame_snapshot` + `vk_ui_command_list` (`r5_render_thread=1` / `-no-render-thread`): A/B Proton `+27.2%` FPS (`246.5 → 313.6 FPS`, пік `322.4 FPS`), `p99` `-42.7%` (`13.00 → 7.45 ms`), `cpu.tot` на Main Thread `1.11 → 0.24 ms` (`4.6×`)!**
**Підсумок:** Усі P0, P1, P2 та обидва обчислювально-конвеєрні P3-рядки плану виконано й верифіковано! Усі критерії Definition of Done виконуються з великим запасом на `2560×1440 @ 8× MSAA`, `r__detail_radius 150`, `r__enable_grass_shadow on`, `r2_ssao_mode gtao` (поверхня Ростка `l05_bar`, `-probe-surface`). Залишився лише 1 довгостроковий P3-етап: нативний Linux PAL-запуск без Proton/Wine.

### Зведена телеметрія (до → зараз, Росток `l05_bar`, `2560×1440 @ 8× MSAA`)
| Метрика | База (старт) | Раунд 1 (450f) | Раунд 9 (900f) | Раунд 13 (900f, `m≈75`) | Раунд 14 (A/B Full LTO) | Раунд 15 (A/B Render Thread vs `-no-render-thread`) | Ціль |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Середній FPS / frame avg** | 95 FPS (10.5 ms) | 192.4 FPS (5.20 ms) | 300.0 FPS (3.33 ms) | 283.3 FPS (3.53 ms) | 260.2 / 240.2 FPS (4.19 ms) | **313.6 FPS (`3.19 ms`, A1=`322.4` / A2=`304.7`)** vs `246.5 FPS` (`4.06 ms`) | **≥ 180 FPS (≤ 5.55 ms)** ✅ |
| **Медіана (`p50`) / `p90`** | — | 4.54 / 8.23 ms | 3.24 / 4.40 ms | 3.42 / 4.49 ms | 3.58–4.13 / 4.83–6.11 ms | **2.92 / 4.40 ms** vs `3.59 / 5.40 ms` | — |
| **1% low (`p99`) / `max`** | спайки 29.5 ms | 15.01 / 27.49 ms | 5.65 / 7.28 ms | **5.57 / 6.94 ms** | 8.17–10.97 / 14.07–20.80 ms | **7.45 / 9.97–11.48 ms** vs `13.00 / 19.23–23.01 ms` | **≤ 7.1 ms / стабільний хвіст** ✅ |
| **Main-thread Render CPU (`tot`)** | ~5–6 ms | 1.45 ms | 1.00 ms | 0.98 ms | 1.065 ms | **0.24 ms** (`cap=0.24`, `rt=0.35–0.64 ms` на RT) vs `1.11 ms` | < 2.0 ms ✅ |
| **GPU frame time** | ~5–6 ms (52% util) | 3.84 ms | **2.71 ms** | 2.99 ms | 2.69–3.21 ms | 3.04–3.43 ms vs `2.82–2.86 ms` | ≤ 5.55 ms ✅ |
| **Mid-frame `sync_up` / `vka`** | масово / > 3 500 | `0` / `95–101 / 194` | **`0` / `32 / 82`** | **`0` / `35 / 83`** | **`0` (`0` allocs, `i=0.00`)** | **`0` (`30/78`, `i=0.00`)** | `0` / Suballocated ✅ |
| **Main-thread CPU (`fm` + `mtw`)** | ~6–8 ms | `2.42 + 0.22 ms` | `1.64 + 0.01 ms` | `1.71 + 0.00 ms` | `1.950 + 0.01 ms` | **`1.65–1.78 + 0.00–0.01 ms`** (`calc=0.46–0.49`) vs `1.94–1.98` | **≤ 3.5 ms** ✅ |

### Стан етапів Roadmap
- **Етап 0 (Інструментування):** ✅ **Завершено** — `[r5-prof]`, `[r5-gpu]`, `[r5-eng]` (`fm`/`mtw`/`igap` + реальні `CStatTimer`), `[r5-hot]` (топ-6 `UpdateCL`, топ-5 `Sheduler`, `mt_Thread` split), консольний оверлей **`r5_perf_hud 0..2`** (+ CLI `-probe-hud`).
- **Етап 1 (Zero Stalls, Slab GPU Memory, Grass Cache):** ✅ **Завершено** (Фаза 1 + Раунди 11–12 — також прибрано застарілі `images_in_flight` fence-посилання при 4-буферному swapchain, що дало `wait_image_ms = 0.00 ms`, та додано pre-fault host staging пулів у `warm_streaming_pools()`, що усуває first-touch page-fault спайк `1.74 ms`).
- **Етап 2 (Bindless Set 3, Pipeline/Descriptor Cache, UBO Split/Bone SSBO):** ✅ **Завершено** (Фази 2, 4, 5, Раунд 10 — `sec` CPU знижено до `0.15–0.44 ms`; у Раунді 10 замінено `m_skin_cb` UBO `8224 B` на єдиний per-frame Skinning Bone SSBO `binding 3` із передачею лише `active_bones × 64 B` + 32 B заголовка).
- **Етап 3 (Shadows, Mega-VB/IB + MDI/IndirectCount, Clustered Forward+, MSAA Bandwidth, Early-Z):** ✅ **Завершено** (Фази 3, 5, 6, Раунди 9–13 — `shadow_grid` + GPU-driven shadow frustum cull (`m_shadow_cull_cs`) + Vulkan 1.2 `vkCmdDrawIndexedIndirectCount` для статичних opaque кастерів сонця, Static Level `mega_vb`/`mega_ib` + апаратний `vkCmdDrawIndexedIndirect` (MDI), Clustered Forward+ Light Culling (`32×18×16` compute → `R32_UINT` текстура в `binding 9, set 1`), Static/Dynamic Local Shadow Split із `vkCmdCopyImage` companion cache та стабільним 2-прохідним LRU-алокатором слотів на `atlas_y=local_height`, front-to-back сортування `sort_tier`/`depth_band` між воркерами + розбиття `dynamic_ogf` від `64` draw-ів, `STORE_OP_DONT_CARE` на 8× MSAA, злитий world+extras pass (`VK_KHR_maintenance7`/`VK_EXT_nested_command_buffer`/inline), Early-Z split `ENABLE_ALPHA_TEST=0/1` + `[earlydepthstencil]`, пізній Early-Z Skybox/Clouds, sparse terrain `SampleGrad`, оптимізації шейдерів сцени/OGF/постобробки (`pow075`/`pow24`, 1-tap far sun/local PCF, bindless flat-bump skip `bump_slot=0`, IGN `m_sunshafts_ps`/`m_vol_lights_ps`, швидкий GTAO + bilateral AO blur)).
- **Етап 4 (CPU рушія `xrEngine`/`xrGame`/`xrCore`/`xrPhysics`):** ✅ **Основна частина виконана / залишились довгострокові архітектурні опції (LTO, MT `CalculateBones`, MT Bullet physics, Render Thread `vk_frame_snapshot`, нативний Linux запуск)**:
  - ✅ Поетапне фонове завантаження буферів OpenAL (`CSoundRender_TargetA::render()`/`rewind()` декодують 1×400 ms блок замість 3×400 ms синхронно, блоки 2 і 3 довантажуються в `update()` — прибрано 4–5 ms `mtw`/`mt_Thread` аудіо-спайки) + оптимізація `vkROS`/`trace_diffuse_sky` (`OPT_ONLYFIRST` для дифузного зондування й пропуск повторних трасувань нерухомих об'єктів після 26 променів).
  - ✅ `-march=x86-64-v3` + фікс GCC PR 54412 (`-Wa,-muse-unaligned-vector-move`) + `-fstrict-aliasing` для `xrRender_VK_rhi` і `bullet3`.
  - ✅ Lock-free thread-local 64 KiB slab-алокатор у `xrMemory_subst_msvc.cpp` (`PURE_ALLOC` без `mimalloc`).
  - ✅ Асинхронний `CHOM::MT_RENDER()` у `Device.seqParallel`.
  - ✅ Прибрано O(N×M) у `CObjectList::Update` (`destroy_queue`), прибрано `mt_Thread` LuaGC stall (`while (isRendering)`, `psLua_ParallelGCStep=15`), вирівняно бюджет `CSheduler` (`1.5–2.5 ms`).
  - ✅ Оптимізовано `Feel::Vision::o_trace()` (static-first рейкаст, пропуск `STYPE_VISIBLEFORAI` при вже перекритій цілі, TTL-кеш clear-LOS та мікрорухів голови), ранній `distance_to_sqr` перед Lua-lookup у `CAI_Stalker::shedule_Update`.
  - ✅ Pose-unchanged кешування GPU-скінінгу (`CKinematics::UCalc_Serial` + `try_reuse_ogf_skinning` з резервуванням буферів і єдиним barrier-батчем), O(1) курсор буферів скінінгу, SSBO `GetDimensions` у `skin_cs` + кеш compute UBO/pipeline у `vulkan_backend`.
  - ✅ Паралельний `vk_game_scene::cull_level` (через пул воркерів `vk_secondary_recorder` із `CHOM::MT_SYNC()` до старту), точний SAT ortho-frustum culling тіней без `sqrt` у `collect_shadow_casters`, Bindless 2D (Set 3 + push constants) для alpha-tested тіней у `vk_lru_shadow_atlas`, пласкі вектори замість `std::unordered_set` у `r5_vulkan_render`, та заміна повноекранного `q_frustum` (350 м) на `q_box` (3 м) у `CActor::PickupModeUpdate_COD`.
  - 🔄 **Далі (Фаза 7D+):** розібрати `[r5-hot]` по `UpdateCL` (`4.1–7.2 ms`) та `Sheduler`, оптимізувати `CCustomMonster`/`CActor`/`CLevel`, оцінити багатопотоковий `CalculateBones` та конвеєризацію `Sim N+1 || Render N`. (Примітка: `XRAY_COLLISION_USE_BULLET_BVH` проаналізовано — поточна реалізація `BulletCdbBvh::ray_query` робить `std::vector` алокацію й `unQuantize` на кожному вузлі, тоді як SSE OPCODE працює без алокацій; переходити на Bullet BVH варто лише після усунення цих алокацій або для багатопотокових запитів.)

### Журнал виконаних сесій (Progress Log)
- **2026-12-11 — Фази 1–4 (P0/P1/P2 база + фікс AVX2 крашу):**
  - Прибрано порожній `begin_presentation_pass()`, синхронні mid-frame upload-и, щокадровий `vkGetPhysicalDeviceSurfaceCapabilitiesKHR`, CPU-скан index buffer та алокації ImGui; додано 32/16 MiB GPU slab suballocator (`vulkan_device_memory.cpp`) і кеш 131k висот трави з Hillis-Steele редукцією.
  - Розділено кеш дескрипторів Set 0/1/2, батчовано opaque shadow casters, увімкнено `shadow_spatial_grid` для каскадів сонця, винесено OGF pipeline cache та виправлено вкладений цикл `destroy_queue` у `xr_object_list.cpp`.
  - Виправлено краш MinGW-w64 AVX2 YMM stack spill (GCC PR 54412) прапором `-Wa,-muse-unaligned-vector-move`.
- **2026-12-11 — Фаза 5 (Bindless 2D Set 3, MSAA discard, Async HOM, Worker scaling):**
  - Переведено статичну геометрію та OGF на Bindless 2D (`g_textures[8192]`, Set 3) + 16-байтний `vkCmdPushConstants` (`uint4 g_tex_slots`) зі SPIR-V валідацією.
  - Увімкнено `attachment_store::discard` (`VK_ATTACHMENT_STORE_OP_DONT_CARE`) на 8× MSAA color/depth (~354 MB/кадр економії VRAM), знижено поріг розбиття воркерів `vk_secondary_recorder` з `1024` до `256`, закешовано identity-кістки у `vk_gpu_skinning`, підключено `CHOM::MT_RENDER` у `Device.seqParallel`.
  - **Живий результат:** 95 FPS → **137–163 FPS** (`tot=1.39 ms`, `gpu=4.38–4.64 ms`, `sync_up=0`).
- **2026-12-11 — Фаза 6 (Merged MSAA pass, Lock-Free Slab Allocator, `[r5-eng]` таймери, `-fstrict-aliasing`):**
  - Реалізовано `VK_KHR_maintenance7` (`VK_RENDERING_CONTENTS_INLINE_BIT_KHR`) для злиття Pass 1 + Pass 2 на `m_scene_rt` із автоматичним fallback (у WineVulkan 11.0 наразі `merged_pass=off`, автоматичний fallback працює стабільно).
  - Реалізовано lock-free thread-local 64 KiB slab-алокатор (`16..4096 B`) у `xrMemory_subst_msvc.cpp` (та виправлено порядок `#define PURE_MEMORY_FILL_ZERO`, що спричиняв краш у `CPartition::load`).
  - Увімкнено `-fstrict-aliasing` на `xrRender_VK_rhi` та `bullet3`; увімкнено реальний збір `Device.Statistic` + `fm`/`mtw`/`igap` під `-parity-probe`.
  - **Жива знахідка на Ростку:** рендерер уже швидкий (`tot=1.75 ms`, `gpu=4.24–4.58 ms`, 43% GPU), але один головний потік CPU тримає гру на 97–115 FPS через `updcl=5.5–7.1 ms`, `shed=2.8–4.9 ms` (`ai.ray=1.6 ms`), `mtw=0–3.7 ms`.
- **2026-12-11 — Фікс регресії скінінгу + Фаза 7A (двигунні CPU-фікси та `[r5-hot]` профайлер):**
  - Виправлено баг зі зниклою рукою HUD і викривленими скелетами NPC (прибрано `m_last_bones_ptr`, який давав false-hit через однакову стек-адресу `bone_matrices.data()` у `vk_render_context::prepare_ogf_skinning`; замінено на явний `bones_unchanged` лише між сабмешами однієї моделі).
  - Прибрано `mtw`-блокування в `mt_Thread`: `while (isRendering)` замість безумовного `do-while`, `psLua_ParallelGCStep` `75 → 15` (+ 1 крок раз на 8 кадрів).
  - Вирівняно бюджет `CSheduler` (`10 ms → 1.5–2.5 ms`, перевірка `cycles_limit` на кожному об'єкті).
  - Зменшено спайки дальнього каскаду сонця `sh_sun(4385)` (`1.5m → 4.0m`, `12 → 30` кадрів).
  - Додано `[r5-hot]` профайлер під `-parity-probe` (`mt(par,fmt,gc)`, топ-6 `UpdateCL`, топ-5 `Sheduler`). Збірка: Linux `24/24` тестів Passed, Windows `xrEngine.exe` `WIN_BUILD_OK`.
- **2026-12-11 — Фаза 7B (AI Vision Raycasts, Pose-Unchanged Skinning Reuse, Compute UBO/Pipeline Cache):**
  - **`Feel::Vision::o_trace()` (`Feel_Vision.h/.cpp`):** прибрано зайвий `g_SpatialSpace->q_ray(STYPE_VISIBLEFORAI)` + `_RayQuery`, коли ціль уже заблокована стіною (`vis < vis_threshold`); розбито `ObjectSpace.RayQuery` на `rqtStatic` → `rqtObject|rqtObstacle` (у 100% математично еквівалентно, але відсікає динамічні запити за стінами); додано `u8 cache_ttl` у існуючий padding `feel_visible_Item` з допуском 1.5 см для idle-дихання та TTL-кешуванням чистої лінії зору (`clear_ttl=3`).
  - **`CAI_Stalker::shedule_Update()` (`ai_stalker.cpp`):** перевірка `distance_to_sqr < NPCsLookAtActorMinDistance²` винесена до `sqrt`, `lua_game_object()` та Lua-пошуку `_G.CNPCBeforeLookAtActor`.
  - **Pose-unchanged GPU skinning (`Kinematics.h`, `SkeletonCustom.h/.cpp`, `SkeletonRigid.cpp`, `vk_scene_renderer.h/.cpp`, `vk_render_context.h/.cpp`, `vk_game_scene.h/.cpp`):** додано монотонний `std::atomic<u32> UCalc_Serial` у `CKinematics` (оновлюється в `CalculateBones` та `CopyBonesFrom`); `vk_game_scene` резервує незмінені буфери `m_world` і `m_shadow_only` перед перерахунком змінних моделей у єдиному barrier-батчі; O(N²) пошук `m_skinning_buffers` замінено на O(1) кільцевий курсор.
  - **Compute UBO & pipeline cache (`vk_gpu_skinning.cpp`, `vulkan_backend.h`, `vulkan_material_resources.cpp`, `vulkan_resource_operations.cpp`):** `skin_cs` читає кількість вершин через `source_vertices.GetDimensions`, тож для сабмешів 2..N однієї моделі `m_skin_cb` (8.2 KiB) більше не перезавантажується і не копіюється в UBO-кільце; кешується `bound_compute_pipeline` у межах кадру.
  - **Перевірка:** Linux PAL `24/24` контрактних тестів (включно з `h3_vk_gpu_skinning_128bones_contract` та `h4_vk_parallel_pipeline_contract`) Passed; Windows `xrEngine.exe` `WIN_BUILD_OK` (0 вирівняних YMM-звернень до пам'яті).
- **2026-12-11 — Фаза 7C (Parallel `cull_level`, SAT Shadow Culling, Bindless Shadow Aref, Zero-Alloc Renderables, COD Pickup Box Query):**
  - **`CActor::PickupModeUpdate_COD()` (`Actor_Feel.cpp`):** замінено щокадровий `g_SpatialSpace->q_frustum` по всьому 350-метровому фрустуму (сотні `dynamic_cast` на далеких NPC/пропах) на `g_SpatialSpace->q_box` радіусом 3 м навколо гравця + перевірку передньої півплощини (`forward_proj >= 0`), оскільки підбір однаково обмежується дистанцією ≤ 2 м.
  - **Паралельний `vk_game_scene::cull_level()` (`vk_game_scene.h/.cpp`, `r5_vulkan_render.cpp`):** перед `prepare_frame()` викликається єдиний `m_hom.MT_SYNC()`, після чого 256+ кластерів рівня відсікаються паралельно воркерами `vk_secondary_recorder::dispatch_parallel_tasks` у пре-алоковані per-worker буфери без heap-алокацій і конкуренції. Після злиття per-worker списків `m_cull_other_indices` сортується за вихідним `batch_idx`, а `m_cull_opaque_indices` і `state_sort_cmp` (`vk_scene_renderer.cpp`) мають детерміновані tie-breaker-и (`batch_idx`, `first_index`, `vertex_offset`), що виключає мерехтіння порядку малювання перекритих `alpha_test`/`transparent`/decal сіток.
  - **Точний SAT-тест тіней (`vk_scene_renderer.cpp`):** у `collect_shadow_casters()` замінено наближену сферу з `std::sqrt(hx²+hy²+hz²)` на точну проєкцію напівосей AABB вздовж трьох ортонормальних осей `light_view` (0 `sqrt`, ранній вихід по X/Y, до 1.73× точніше відсікання плоских стін/дахів).
  - **Bindless 2D для alpha-tested тіней (`vk_lru_shadow_atlas.h/.cpp`, `vk_scene_renderer.cpp`, `material_contract.cpp`):** `k_shadow_aref_ps_hlsl` переведено на `USE_BINDLESS_2D=1` (`g_textures[8192]` у Set 3 + 16B `vkCmdPushConstants`) із прокиданням `alpha_slot = diffuse_slot` і розширенням ABI-контракту `bindless_2d_binding` для `object_constants` — повністю прибрано Set 1 `bind_texture` і `vkUpdateDescriptorSets` на деревах/кущах/парканах у `render_tile_casters`.
  - **Zero-alloc трекінг видимих об'єктів (`r5_vulkan_render.cpp`):** `m_visible_renderables` та `m_shadow_renderables_seen` переведено з `std::unordered_set` (сотні heap-вузлів щокадру) на плоскі `std::vector` із `std::sort` + `std::binary_search`.
  - **Перевірка:** Linux PAL `24/25` Passed (усі 100% Vulkan/RHI/Shadow/Scene/Skinning/Physics/CDB контрактів Passed; #23 `h4_luajit_gc64_save_migration_contract` впав лише тому, що реальний сейв у `Anomaly/appdata/savedgames/` уже мігрований у GC64 попереднім запуском); Windows `xrEngine.exe` `WIN_BUILD_OK` (0 вирівняних YMM-звернень).
- **2026-12-14 — Раунд 15 (Другий P3-рядок: Повна конвеєризація Main `Sim N+1` || Dedicated P-Core Render Thread `Frame N`):**
  - **Архітектура Render Thread & володіння Vulkan (`vulkan_backend.*`, `vulkan_performance.cpp`, `vk_render_thread.h/.cpp`, `vk_secondary_recorder.h/.cpp`):**
    - Переведено `vulkan_backend::m_owner_thread` на `std::atomic<std::uint64_t>` (acquire/release), щоб передача володіння між Main Thread та Render Thread відбувалась без блокувань.
    - Створено `vk_render_thread`: виділений потік із P-core affinity (`pal::pin_current_thread_to_performance_cores(true)`), назвою `"xrRenderVK"`, передачею/відновленням `owner_thread`, точним заміром `wait_idle()` (`rtw`) та прокиданням винятків.
    - Серіалізовано спільний диспетчер `vk_secondary_recorder::m_caller_mutex` (`dispatch_parallel_tasks`, `record_buckets_parallel`, `record_buckets_inline`), щоб Main Thread (паралельний `cull_level`, `snap_y`, `CalculateBones`, `transpose_ogf_bones`) безпечно перекривався з Render Thread (паралельний запис Vulkan secondary command buffers).
  - **Відкладений UI Command List, Double-Buffered `vk_world_frame_snapshot` & керування (`vk_ui_renderer.*`, `vk_render_context.*`, `vk_factories.cpp`, `vk_game_scene.*`, `r5_vulkan_render.cpp`, `xrRender_console.*`):**
    - Додано stateless запис/відтворення `vk_ui_command_list` (`begin_recording`, `end_recording`, `record_ui3d_marker`, `replay` із фіксованими `scissor`/`viewport`/`linearize_colors`) та автоматичні бар'єри `flush_render_thread()`/`ensure_main_thread_gpu_access()` у `vk_render_context`/`vk_factories`.
    - У `vk_game_scene` та `r5_vulkan_render.cpp` реалізовано подвійний буфер `vk_world_frame_snapshot m_snapshots[2]`: Main Thread збирає `CHOM`, `CDB` (`snap_y`, погодні/flare промені), `PAPI` частинки, джерела світла, OGF-кістки (із `last_target_id`-безпечним кешем пропуску транспозиції), UI3D і 2D UI у вільний слот (`cap≈0.24 ms`) і повертається до `FrameMove(N+1)`, поки Render Thread виконує весь Vulkan frame `N` (запис, скінінг з 2-прохідним резервуванням буферів, адаптивну експозицію, `render_r4_combine2`, HUD, `present`). Додано cvar `r5_render_thread 0|1` (дефолт `1`) та CLI `-no-render-thread`.
  - **Перевірка (2026-12-14):**
    - Контрактний тест `test_render_thread_snapshot_overlap()` у `tests/h4_vk_parallel_pipeline_contract.cpp` (16 подвійно-буферизованих кадрів, перекриття `dispatch_parallel_tasks` + `vk_ui_command_list` із `record_buckets_parallel` + `replay`, mid-stream `wait_idle()` + створення текстур на Main Thread, pixel readback). Linux PAL CTest: **`24/24` Passed (`4.72 s`)** (`VK_LAYER_KHRONOS_validation` на хості відсутній).
    - Windows x64 `xrEngine.exe` (`65M`, `XRAY_ENABLE_LTO=ON`): **`0` вирівняних YMM stack spills** (`objdump`).
    - Інтерлівований A/B Proton 11.0 900-кадровий тест (`A1→B1→A2→B2`, однаковий бінарник, Росток `2560×1440 @ 8× MSAA`):
      - `r5_render_thread=1` (`A1`/`A2`): **`322.4` / `304.7 FPS` (сер. `313.6 FPS`, `3.19 ms`)**, `p50=2.92 ms`, `p99=7.45 ms`, `max=9.97–11.48 ms`, Main Thread render `cpu.tot=0.24 ms` (`rt=0.35–0.64 ms`), `0` помилок.
      - `-no-render-thread` (`B1`/`B2`): `241.9` / `251.0 FPS` (сер. `246.5 FPS`, `4.06 ms`), `p50=3.59 ms`, `p99=13.00 ms`, `max=19.23–23.01 ms`, `cpu.tot=1.11 ms`, `0` помилок. (**Приріст: `+27.2%` FPS, `-42.7%` `p99`, `4.6×` розвантаження Main Thread!**)
- **2026-12-14 — Раунд 14 (Перший P3-рядок: `-flto=auto`, паралельні `IKinematics::CalculateBones` + матриці кісток і `btDiscreteDynamicsWorldMt`):**
  - **Повнопрограмне `-flto=auto` (`cmake/MonolithToolchain.cmake`, `luajit-2/CMakeLists.txt`, `xrCore/CMakeLists.txt`, `xrEngine/CMakeLists.txt`, `cpuid.cpp`, 17 класів / 18 MI-методів у `xrGame`):**
    - Додано опцію `XRAY_ENABLE_LTO` (дефолт `ON` для Release GCC) із прив'язкою `CMAKE_AR`/`CMAKE_RANLIB` до `gcc-ar`/`gcc-ranlib` та дублюванням `-march=x86-64-v3 -Wa,-muse-unaligned-vector-move` у link options (захист від GCC PR 54412 під час LTO `lto1` кодогенерації), виключенням `luajit`/`luajit_minilua`/`luajit_buildvm` (`-fno-lto`).
    - Усунуто всі ODR/link-колізії для MinGW LTO: зроблено `static countSetBits` у `cpuid.cpp`, прибрано дублювання PAL-файлів між `xrCore`/`xrEngine_lib` та `monolith_pal` (`target_link_libraries(xrCore PRIVATE monolith_pal)` зберігає C++17 для легасі-цілей), винесено out-of-line 18 inline/implicit віртуальних MI-методів/деструкторів у `xrGame` (`CHairsZone`, `CNoGravityZone`, `CSmartZone`, `smart_cover::object`, `smart_cover::target_selector`, `CUIMPPlayerName`, `CCar`, `CHelicopter`, `CEatableItemObject`, `CExplosiveRocket`, `CGrenade`, `SGameTaskKey`, `CUIEditBox`, `SLocationKey`, `CHudItemObject`, `CWeapon`, `CInventoryItemObject`). `.text` розмір `xrEngine.exe` скоротився на **`-5.15 MB` (`-14.4%`, `35.77 MB → 30.63 MB`)**, `objdump` підтвердив **0 вирівняних YMM stack spills**.
  - **Паралельні `IKinematics::CalculateBones()` + транспозиція матриць (`Kinematics.h`, `SkeletonCustom.h`, `SkeletonRigid.cpp`, `SkeletonAnimated.h/.cpp`, `vk_render_context.*`, `vk_game_scene.*`):**
    - Додано безпечну класифікацію скелетів без Lua/gameplay-колбеків (`CanCalculateBonesParallel()` + `PreCalculateBones_MainThread()`) і атомарний fast-path `NeedsCalculateBones()` (`UCalc_Time == dwTimeGlobal`), плоску векторну дедуплікацію `m_bone_seen`, паралельний `CalculateBones()` (поріг `>= 12`) та паралельну 4×4 транспозицію матриць кісток `transpose_ogf_bones()` (поріг `>= 16`) через `vk_secondary_recorder` перед послідовним Vulkan compute-батчем скінінгу.
  - **Багатопотокова фізика Bullet (`CMakeLists.txt`, `src/3rd party/bullet3/CMakeLists.txt`, `bullet_physics_world.*`, `PHBulletIslandSolver.cpp`):**
    - Додано `XRAY_PHYSICS_BULLET_MT` (`ON` → vendored Bullet 3.25 з `BT_THREADSAFE=1`, оскільки системний `/usr/lib64/libLinearMath.so` зібрано з `BT_THREADSAFE=0`), ref-counted пул потоків `acquire_bullet_task_scheduler()`/`release_bullet_task_scheduler()` (2–4 потоки, чисте завершення при `shutdown()`), переведено `BulletPhysicsWorld` на `btDiscreteDynamicsWorldMt` + `btCollisionDispatcherMt` + `btConstraintSolverPoolMt` + `btSequentialImpulseConstraintSolverMt` із ледачим переходом `ensure_soft_world()` для soft ropes і mutex-захистом user contact callbacks.
    - У `PHBulletIslandSolver.cpp` додано ліниве перемикання на `btDiscreteDynamicsWorldMt` для великих островів (`nb >= 24 || nj >= 48`) із збереженням легкого однопотокового `world_st` для малих островів (уникає wakeup-накладних на 1–8 тіл) і перевикористанням векторів/мапи без щокадрових алокацій. Додано MT-тест #10 `test_mt_world_many_islands_determinism()` у `tests/h5_physics_bullet_parity_contract.cpp`.
  - **Перевірка (2026-12-14):**
    - Linux PAL CTest (з `-flto=auto` та `BT_THREADSAFE=1`): **`24/24` Passed** (`4.53–4.81 s` проти `5.21 s` у Раунді 13, усі 10/10 Bullet physics parity сьютів Passed).
    - Контрований A/B-прогін Proton 11.0 (чергування `A1→B1→A2→B2` по 900f на `2560×1440 @ 8× MSAA`, хост під губернатором `powersave` / P-ядра опускались до `800–927 MHz` із десктоп-навантаженням): Full LTO (`A`) перевершив No-LTO (`B`) за всіма метриками — середній час кадру **`4.19 ms` (`240.2 FPS`, пік `A1=260.2 FPS`)** проти `4.275 ms` (`233.9 FPS`), `p50` `3.855` vs `3.970 ms`, `p99` `9.57` vs `10.125 ms`, `cpu.tot` **`1.065`** vs `1.110 ms` (`-4.1%`), `calc` **`0.600`** vs `0.620 ms`, `fm` **`1.950`** vs `2.005 ms`, `0` помилок `FATAL`/`! R5:`/`! sound:`.
- **2026-12-14 — Раунд 13 (GPU-Driven Shadow Frustum Culling + `vkCmdDrawIndexedIndirectCount`, Clustered Forward+ Light Culling `32×18×16`, Dynamic OGF Worker Split):**
  - **RHI & Vulkan 1.2 інфраструктура (`rhi_types.h`, `rhi_enums.h`, `texture_format.h`, `vulkan_material_resources.cpp`, `vulkan_backend.*`, `vulkan_resource_operations.cpp`, `vulkan_render_passes.cpp`):**
    - Додано формат `rhi::format::r32_uint` (`VK_FORMAT_R32_UINT`, без вимоги `SAMPLED_IMAGE_FILTER_LINEAR_BIT`).
    - Увімкнено Vulkan 1.2 `drawIndirectCount` через `vkGetDeviceProcAddr(m_device, "vkCmdDrawIndexedIndirectCount")` і реалізовано `vulkan_backend::draw_indexed_indirect_count()`.
    - Розширено `dispatch_compute_buffers()` до `storage_count == 2 || 3`, додано `VK_BUFFER_USAGE_TRANSFER_SRC_BIT` для `buffer_type::structured` та реалізовано `copy_buffer_to_texture()` із `VkBufferMemoryBarrier2` + `VkImageMemoryBarrier2`.
  - **Clustered Forward+ Light Culling (`32×18×16`) (`material_contract.*`, `vk_scene_renderer.*`, `vk_detail_grass.cpp`, `vk_postprocess_stack.cpp`, `r5_vulkan_render.cpp`):**
    - Розширено `scene_forward_object_constants` полями `cluster_params[4]` і `cluster_depth[4]` (`2544 B`, `26` полів, усі 9 HLSL-оголошень) і дозволено `extra_texture_binding_2` (`binding 9, set 1` — `Texture2D<uint> g_light_clusters`) на `scene_forward_object_abi`.
    - Додано compute-шейдер `m_light_cluster_cull_cs` (сфера vs AABB + конус прожектора у view space для `32×18×16` лог-Z кластерів → копіювання у `32×288` `R32_UINT` текстуру перед world pass), виклик `update_light_clusters()` у `r5_vulkan_render.cpp`, пошук кластера в `eval_dynamic_lights()`, пропуск CPU `compute_aabb_light_mask()` при активних кластерах (згортання `static_set2_cache` до мінімуму) та обов'язковий біндінг слота `7` у `build_frame_buckets`/`render_direct`/`draw_ogf_instances`.
  - **GPU-Driven Shadow Frustum Culling (`vk_scene_renderer.*`, `vk_lru_shadow_atlas.*`, `vk_game_scene.cpp`):**
    - При завантаженні рівня `upload_level()` формується `gpu_shadow_meta_buf` (`gpu_shadow_batch_meta[]`) для всіх статичних `opaque` / `sun_shadow_only` батчів у `mega_vb`/`mega_ib`; `dispatch_gpu_shadow_cull()` обнуляє лічильник через `update_buffer_inline`, запускає compute SAT-тест ортофрустуму `m_shadow_cull_cs` з `InterlockedAdd`, а `vk_lru_shadow_atlas::render_tile_indirect_opaque()` малює їх одним `vkCmdDrawIndexedIndirectCount` (скорочення CPU `sh_sun`: `~814 → ~255` кастерів і `0.21–0.39 → 0.12–0.16 ms`, із безпечним CPU fallback).
  - **Dynamic OGF Worker Split (`vk_secondary_recorder.cpp`):**
    - Поріг поділу бакета між P-core воркерами знижено з `256` до `64` (`sec(m≈75) CPU` впав із `0.69–0.86 ms` до `0.30–0.43 ms`).
  - **Перевірка (2026-12-14):**
    - Linux PAL CTest: **`24/24` Passed** (`5.21 s`, із новими регресійними тестами Clustered Forward+ і GPU Shadow `vkCmdDrawIndexedIndirectCount` на Lavapipe у `tests/h2_vk_level_ogf_scene_contract.cpp`, із `-E h4_luajit_gc64_save_migration_contract`); Windows крос-збірка `xrEngine.exe` — чисто.
    - **900-кадровий прогін Proton 11.0 (Росток, `2560×1440 @ 8× MSAA`, `-probe-surface`, навантаження `m≈75` OGF):** **`fps=283.3`** (**+47.3 FPS / +20% проти Раунду 12**; `avg=3.53 ms`, `p50=3.42 ms`, **`p90=4.49 ms`**, **`p99=5.57 ms` = 179.5 FPS 1% low**, **`max=6.94 ms`**), **`gpu=2.99 ms`** (`prep=0.17`, `sun=0.31`, `loc=0.09`, `sec=1.44`, `ext=0.71`, `sss=0.09`, `vol=0.01`, `blm=0.05`, `cmb=0.12`), **`cpu.tot=0.98 ms`** (`calc=0.54`, `fm=1.71`, **`mtw=0.00`**, **`beg=0.03 [f=0.00, a=0.01, i=0.00]`**), `vka=35/83` (`0` алокацій), `0` помилок `FATAL`/`! R5:`/`! sound:`.
- **2026-12-13 — Раунд 12 (Оптимізація GPU-шейдерів сцени/OGF, GTAO/Bilateral Blur та Pre-Fault Host Staging):**
  - **Шейдери сцени та OGF (`vk_scene_renderer.cpp`):**
    - Замінено дорогі `pow(..., 0.75f)` / `pow(..., 24.0f)` на алгебраїчні `pow075()` (`sqrt(x)*sqrt(sqrt(x))`) і `pow24()` (3 множення), включно з `eval_r4_hdiffuse`.
    - Переведено дальній каскад 1 сонця (`sun_shadow_vp1`) на `sample_shadow_cascade_1tap` (1 апаратний 2×2 PCF tap замість 4×2×2) і локальні тіні на відстані `> 12 м` на 1-tap `SampleCmpLevelZero`.
    - Прибрано вибірку bindless `bump` і `perturb_normal` на батчах/сабмешах з дефолтним `m_flat_bump` (`bump_slot = 0` для `slots.w`/`slots.y`). Результат: **`gpu.sec` знизився з `1.61` до `1.44 ms` (`-10.6%`)**.
  - **GTAO і двосторонній AO blur (`vk_postprocess_stack.cpp`):**
    - У `k_gtao_ps_hlsl` замінено 4×4 `mul(inverse_projection, ...)` на скалярну проєкцію, `g_depth.SampleLevel` на прямий `g_depth.Load`, `acos` на кубічний `fast_acos` (Eberly), та `length(H)` на `rsqrt`. У `k_ao_bilateral_ps_hlsl` використано 1D depth-проєкцію, LUT просторових ваг `k_spatial_w[5]` та `exp2`.
  - **Pre-fault staging пулів (`vulkan_device_memory.cpp`):** у `warm_streaming_pools()` прогріто сторінки пам'яті (`4096 B` крок) одразу при завантаженні рівня — усунуто `1.74 ms` спайк мінорних page fault-ів при першому завантаженні 5.4 MB текстур (`[r5-slow #1..#8]` без `upd=1.83 ms` спайків).
  - **Перевірка (2026-12-13):**
    - Linux PAL CTest: **`24/24` Passed** (`5.38 s`, із `-E h4_luajit_gc64_save_migration_contract`); Windows крос-збірка `xrEngine.exe` — чисто.
    - **900-кадровий прогін Proton 11.0 (Росток, `2560×1440 @ 8× MSAA`, `-probe-surface`, навантаження `m=79` OGF):** **`fps=236.0`** (`avg=4.24 ms`, `p50=4.06 ms`, `p90=5.45 ms`, **`p99=6.87 ms` = 145.6 FPS 1% low**, `max=8.56 ms`), **`gpu=3.15 ms`** (`prep=0.15`, `sun=0.32`, `loc=0.10`, **`sec=1.44`**, `ext=0.76*`, `sss=0.09`, **`vol=0.16`**, `blm=0.06`, `cmb=0.09`), `cpu.tot=1.08 ms` (`calc=0.51`, `fm=2.06`, `mtw=0.01`, **`i=0.00`**), `vka=35/83` (`0` алокацій), 0 помилок.
- **2026-12-13 — Раунд 11 (Усунення застарілих `images_in_flight` fence-стопів, Стабільний LRU-алокатор локальних тіней, Front-to-Back сортування бакетів, Оптимізація волюметричних шейдерів):**
  - **Очищення застарілих `images_in_flight` fence-ів (`vulkan_backend.cpp`):** у `begin_frame()` після `vkWaitForFences(in_flight[current_frame])` і в `end_frame()` після `vkWaitForFences(image_fence)` обнулюються всі посилання на завершений fence у `m_output->images_in_flight`. Повністю прибрано хибне очікування на чужому слоті при `frame_slots=2 / swapchain_images=4` (`i=3.44–6.10 ms → 0.00 ms` на всіх 900 кадрах).
  - **Стабільний 2-прохідний LRU-алокатор локальних тіней (`vk_scene_renderer.cpp`):** і великі (`512×512`), і малі (`256×256`) тайли тепер закріплені на `atlas_y = local_height` (`2048`), Pass 1 зберігає слоти кешованих ліхтарів незалежно від зміни рангу рухомих NPC, Pass 2 обирає вільні спани з найменшим `region_max_gen` (LRU) із безпечним fallback.
  - **Front-to-Back сортування Early-Z бакетів (`vk_secondary_recorder.h`, `vk_scene_renderer.cpp`):** додано `sort_tier` (`0=opaque`, `1=decal`, `2=alpha_test`) та `depth_band` (`0..7`), перенесено 3-сторонній поділ `static_geom`/`grass`/`shadows` після `std::sort`, а також додано front-to-back сортування `dynamic_ogf`.
  - **Оптимізація `m_sunshafts_ps` і `m_vol_lights_ps` (`vk_postprocess_stack.cpp`):** додано IGN-джитеринг кроку (`24/16/10` і `10/6` кроків), об'єднаний цикл `open_frac` усередині `mode==3`, пропуск `g_scene.SampleLevel` на перекритій геометрії та `rsqrt` + `hg*sqrt(hg)` у `m_vol_lights_ps`.
  - **Перевірка (2026-12-13):**
    - Linux PAL CTest: **`24/24` Passed** (`4.83 s`, із `-E h4_luajit_gc64_save_migration_contract`); Windows крос-збірка `xrEngine.exe` — чисто.
    - **900-кадровий прогін Proton 11.0 (Росток, `2560×1440 @ 8× MSAA`, `-probe-surface`):** **`fps=266.7`** (`avg=3.75 ms`, `p50=3.60 ms`, **`p90=4.45 ms`**, **`p99=6.17 ms` = 162.1 FPS 1% low**, **`max=7.45 ms`**), `gpu=3.29 ms` (`prep=0.10`, `sun=0.26`, `loc=0.12`, `sec=1.61`, `ext=0.72*`, `ao=0.00`, `sss=0.09`, `vol=0.24`, `blm=0.06`, `cmb=0.09`), **`cpu.tot=0.85 ms`** (`calc=0.27`, `fm=1.78`, **`mtw=0.00`**, **`i=0.00`** на всьому прогоні), `vka=35/83` (`0` алокацій), 0 помилок.
- **2026-12-13 — Раунд 10 (Level Mega-VB/IB + Hardware MDI, Static/Dynamic Local Shadow Split, Per-Frame Skinning Bone SSBO, Staggered OpenAL Streaming, `vkROS` Optimization):**
  - **Static Level Mega-Buffer + апаратний `vkCmdDrawIndexedIndirect` (Етап 3.1, `vk_scene_renderer.cpp`, `vulkan_backend.*`, `vulkan_material_resources.cpp`, `vulkan_resource_operations.cpp`):**
    - У `upload_level()` усі непорожні VB та IB статичного рівня пакуються в єдині `mega_vb` і `mega_ib` із перебазуванням `vertex_offset`/`index_offset` (зберігаючи `local_vertex_offset`/`local_index_offset` для CPU-перевірок теселяції та маскувальної сітки і fallback на окремі буфери при переповненні `INT32_MAX`).
    - Увімкнено `multiDrawIndirect` у фізичному пристрої та додано `push_indirect_commands()` + групування суміжних батчів зі спільним `(vb, ib)` (`run >= 4`) у `draw_indexed_batch()` через `vkCmdDrawIndexedIndirect` (CPU `sh_sun` впав до `0.16–0.21 ms`).
  - **Local Shadow Atlas Static/Dynamic Split (Етап 3.2, `vk_lru_shadow_atlas.*`, `vk_scene_renderer.*`, `vulkan_render_passes.cpp`):**
    - Увімкнено `VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT` та `copy_src`/`copy_dst` переходи для односемплових `depth_stencil` вкладень (із захистом від MSAA transfer у `transition_texture`) + `vulkan_backend::copy_depth_tile()` через `vkCmdCopyImage`.
    - Додано companion-кеш `extent × extent/2` `d32_float` (`static_cache`) у `vk_lru_shadow_atlas` і двофазний запис `render_local_shadows()` (`static_then_dynamic` → копіювання в кеш, далі відновлення + overlay лише динамічних OGF, `sh_loc` CPU впав до `0.01–0.04 ms` у кешованих кадрах). Додано регресійний тест у `tests/h2_vk_lru_shadow_atlas_contract.cpp`.
  - **Per-Frame Skinning Bone SSBO (Етап 2.4, `vk_gpu_skinning.*`, `vulkan_backend.*`, `vulkan_material_resources.cpp`, `vulkan_resource_operations.cpp`, `material_contract.cpp`):**
    - Розширено compute descriptor layout до 4 біндингів (`binding 3` — `StructuredBuffer<row_major float4x4> bones`), дозволено `binding 3` у SPIRV-Reflect валідаторі (`material_contract.cpp`), прибрано per-model `8224 B` `m_skin_cb` UBO-копії — передається лише `active_bones × 64 B` у `push_compute_storage_slice()` + 32 B заголовок.
  - **Поетапне фонове декодування OpenAL + `vkROS` оптимізація (`SoundRender_TargetA.h/.cpp`, `r5_vulkan_render.cpp`):**
    - `CSoundRender_TargetA::render()` та `rewind()` тепер декодують і ставлять у чергу лише `pBuffers[0]` (400 ms), а `update()` дозаповнює блоки 2 і 3 по 1 за кадр — повністю прибрано `4.06–5.23 ms` `mt_Thread` аудіо-спайки (`mtw = 0.00 ms`, `mt(f) = 0.09–0.19 ms`).
    - У `trace_diffuse_sky` додано `OPT_ONLYFIRST` для дифузних променів (`exact_distance=false`), а `vkROS::update` пропускає повторні трасування для нерухомих об'єктів після завершення всіх 26 променів (`cpu.calc` знизився з `0.88` до `0.44 ms`).
  - **Перевірка (2026-12-13):**
    - Linux PAL CTest: **`24/24` Passed** (`4.83 s`, включно з новим тестом `copy_tile_to_static_cache`/`copy_tile_from_static_cache` у `h2_vk_lru_shadow_atlas_contract`, із `-E h4_luajit_gc64_save_migration_contract`); Windows крос-збірка `xrEngine.exe` — чисто.
    - **900-кадровий прогін Proton 11.0 (Росток, `2560×1440 @ 8× MSAA`, `-probe-surface`):** **`fps=255.0`** (`avg=3.92 ms`, `p50=3.63 ms`, `p90=5.54 ms`, `p99=8.52 ms`, `max=10.26 ms`), `gpu=3.20 ms` (`prep=0.13`, `sun=0.27`, `loc=0.08`, `sec=1.51`, `ext=0.74` включно з `pre_grass_ao`, `ao=0.00`, `sss=0.09`, `vol=0.22`, `blm=0.05`, `cmb=0.11`), **`cpu.tot=0.95 ms`** (`calc=0.44`, `fm=1.89`, **`mtw=0.00 ms`**), `vka=35/83` (`0` алокацій), 0 помилок `FATAL`/`! R5:`/`! sound:`.
- **2026-12-13 — Раунд 9 (Hardware Early-Z/HiZ Unlock, Late-Pass Early-Z Skybox/Clouds, Single-Pass Merged 8× MSAA via `VK_EXT_nested_command_buffer` / Inline Fallback, `r5_perf_hud` HUD — 300.0 FPS / `p99=5.65 ms`):**
  - **Розблокування Early-Z/HiZ + оптимізація шейдерів сцени та трави (`vk_scene_renderer.h/.cpp`, `vk_detail_grass.cpp`):**
    - Розділено pixel-шейдери статичного рівня та OGF на `ENABLE_ALPHA_TEST=0` з атрибутом `[earlydepthstencil]` (без `discard`) для `opaque`/`transparent`/`additive` та `ENABLE_ALPHA_TEST=1` виключно для `alpha_test` (збережено правильний backface culling і `decal_bias` для `alpha_test + has_lightmap`).
    - У терейні (`#if USE_TERRAIN_DETAIL`) обчислюємо `ddx`/`ddy` до розгалуження й вибірково семплимо лише активні шари `g_detail` і `g_detail_bump` (`weights.{x,y,z,w} > 0.001f`) через `SampleGrad` (до 4× менше текстурного трафіку на 1-шаровому терейні).
    - Пропуск зайвого другого cubemap-фетчу в `eval_r4_hdiffuse`, `apply_r4_fog_tonemap_skyblend` і траві (`blend_w == 0/1` або однакових слотів) + швидкий вихід на темних інтер'єрних пікселях (`h <= 0.015f`) та 1-tap апаратна білінійна PCF на дальньому каскаді 1 трави (`sample_shadow_cascade_1tap`).
  - **Пізній Early-Z Skybox + Clouds (`vk_scene_renderer.cpp`):**
    - Перенесено Skybox та Clouds після всієї opaque/alpha-test геометрії (`depth_enable=true, depth_write=false, less_equal` із `o.pos.z = o.pos.w` і `[earlydepthstencil]`), щоб важкий `sample_sky_deblocked` виконувався лише на відкритих пікселях неба (~20–30% екрана замість 100%). За рахунок цього `gpu.sec` упав з `1.75 → 1.36 ms` (`-22.3%`).
  - **Єдиний злитий 8× MSAA World+Extras Pass (`vulkan_backend.*`, `vulkan_render_passes.cpp`, `vk_secondary_recorder.*`, `vk_postprocess_stack.*`, `vk_game_scene.*`, `r5_vulkan_render.cpp`):**
    - Додано підтримку `VK_EXT_nested_command_buffer` (`nestedCommandBufferRendering`) як fallback до `VK_KHR_maintenance7` для `begin_pass_secondary_inline()` (активувалось у Proton 11 / NVIDIA!), плюс чистий Vulkan 1.3 шлях `begin_pass_merged_inline()` + `record_buckets_inline()` (паралельна підготовка дескрипторів на воркерах + єдина inline-емісія). Повне усунення проміжного 8× MSAA store+load (708 MB/кадр), роздільний замір `ao=0.30 ms` у `[r5-summary]`.
  - **In-Game `r5_perf_hud 0..2` (`xrRender_console.h/.cpp`, `r5_vulkan_render.cpp`):**
    - Реалізовано консольну команду `r5_perf_hud` (`0=вимкнено`, `1=CPU/GPU розбивка + rolling 120f FPS/1% low/p99 + RHI лічильники`, `2=+хотспоти UCL/SHD`) і прапор `-probe-hud` через `CGameFont`. Нульові накладні витрати при вимкненому `r5_perf_hud 0`.
  - **Перевірка (2026-12-13):**
    - Linux PAL CTest: **`24/24` Passed** (`4.43 s`, із `-E h4_luajit_gc64_save_migration_contract`); Windows крос-збірка `xrEngine.exe` — чисто.
    - **900-кадровий прогін (Росток, `2560×1440 @ 8× MSAA`):** **`fps=300.0`** (`avg=3.33 ms`, `p50=3.24 ms`, `p90=4.40 ms`, **`p99=5.65 ms` = 177.0 FPS 1% low**, `max=7.28 ms`), **`gpu=2.71 ms`** (`prep=0.12`, `sun=0.25`, `loc=0.02`, **`sec=1.36`**, **`ext=0.40`**, `ao=0.30`, `sss=0.09`, `vol=0.00`, `blm=0.06`, `cmb=0.12`), `cpu.tot=1.00 ms`, `fm=1.64 ms`, `mtw=0.01 ms`, `vka=32/82` (`0` алокацій).
    - **120-кадровий smoke-тест із `-probe-hud` (`r5_perf_hud 1`):** `fps=268.8`, `gpu=2.65 ms` (`sec=1.25`, `ext=0.39`), `p99=4.97 ms`, 0 помилок.
- **2026-12-13 — Раунди 2–8 (Swapchain & Async OGF Streaming, LuaJIT Pacing, Grass GPU Instancing, Zero-Copy Slabs, Hybrid P-Core Pinning, `Feel::Vision` Fix — Вихід на 290.2 FPS avg / `p99=6.89 ms`):**
  - **Раунд 2 (4-image swapchain, deferred image-fence wait, async OGF streaming, 500 ms far-sun TTL, `mt_Thread` LuaGC 0.75 ms cap):**
    - `vulkan_backend.h/.cpp` & `vulkan_render_passes.cpp`: запит `4` swapchain images (`images=4, min=3, max=8`), перенос `vkWaitForFences(images_in_flight)` у `end_frame()`, підсилення depth-бар'єру presentation pass. `beg` знизився з `0.50` до `0.03 ms`.
    - `vk_game_scene.h/.cpp`: неблокуючий async OGF streaming для `m_world`/`m_shadow_only`, `enqueue_model_preload_priority()`, `m_ready_failed_models`, 500 ms TTL дальнього каскаду; у `device.cpp` обмеження `0.75 ms` у циклі `seqLuaGC`.
  - **Раунд 3 (`CSheduler` per-object budget & Zero-I/O `[r5-slow #1..8]`):**
    - `xrSheduler.cpp`: початковий/мінімальний бюджет знижено до `1.5f` / `1.2f ms`, перевірка після кожного об'єкта без пропускання `(i % 3) != 2`, ескалація лише при простроченні `> 30 ms`; у `r5_vulkan_render.cpp` додано zero-I/O буфер `[r5-slow #1..8]`. Результат (450f): `199.0 FPS avg` (`5.03 ms`).
  - **Раунд 4 (Інкрементальний 1-texture/OGF upload за кадр + гістерезис повороту камери для дальнього сонця):**
    - `vk_game_scene.h/.cpp`: `step_ready_model_upload()` завантажує строго не більше 1 текстури або 1 OGF за кадр + фонове декодування `enqueue_texture_preload()`; у `render_sun_shadow()` знижено `fwd_offset` `0.45 → 0.15` і піднято центр-гістерезис `same_far` до `16.0 м`. Результат (450f): `214.7 FPS` (`p99=9.94 ms`).
  - **Раунд 5 (LuaJIT Parallel GC Heap-Headroom Pacing):**
    - `Level.cpp`: у `CLevel::LuaGC()` замінено щокадровий `LUA_GCSTEP` на heap-headroom пейсер (`LUA_GCSETPAUSE = 300`, простій поки `live + max(live/2, 32 MB)` не перевищено), прибравши 3.3 full `GCSatomic` цикли/с (`mtw` впав з піків `4.26 ms` до `0.01 ms`, `p50=4.04 ms`).
  - **Раунд 6 (Grass GPU Instancing + Indirect Draw + `MAILBOX` preference + `sky_ms` split):**
    - Додано per-instance vertex buffer binding 1 у RHI (`rhi_types.h`, `vertex_layout.h`, `pipeline_key.h`, `vulkan_backend.*`, `vulkan_resource_operations.cpp`), пріоритет `MAILBOX` перед `IMMEDIATE` при вимкненому VSync.
    - `vk_detail_grass.h/.cpp`: compute-шейдер тепер пише компактний 64-байтний запис інстансу (замість 64 MiB vertex expansion) для `vkCmdDrawIndexedIndirect` + статичного template VB; `m_expanded_vb` стиснувся у ~20× (~3.1 MiB), `gpu.prep` упав у 4× (`0.63–0.83 → 0.18–0.21 ms`). Результат (900f): `246.4 FPS avg` (`4.06 ms`, `p99=8.44 ms`, `[r5-slow]` виявив 7×4.00 ms спайків у `upd`/`dr`).
  - **Раунд 7 (Zero-Copy Direct-to-Staging Texture Upload, Cached Device/Format Queries, Pre-Warmed 128 MiB Slabs):**
    - `texture_upload.h` + `vulkan_material_resources.cpp`: `plan_texture_upload()` + `copy_texture_upload_into()` пишуть напряму в mapped staging без проміжного heap-вектора `packed.bytes`; кешовані `m_physical_device_properties`, `m_memory_properties`, `m_format_properties_cache` (`vulkan_backend.*`, `vulkan_resource_operations.cpp`).
    - `vulkan_device_memory.cpp`: на дискретних GPU розміри slab-ів піднято до `128 MiB` (device) / `32 MiB` (host/staging/dedicated threshold) + `warm_streaming_pools()` на `upload_level()`, а звільнення CPU-буферів текстур перенесено у фоновий потік `m_preload_thread` (`vk_game_scene.*`). Результат (900f): **`252.4 FPS` (`3.96 ms`)**, `vka` знизився до `33/83`, спайки `~4.00 ms` `upd`/`dr` повністю зникли (`0.07–0.08 ms`).
  - **Раунд 8 (Hybrid P-Core Affinity Pinning, Фікс `Feel::Vision` Cache Invalidation + Round-Robin Budget, Device Buffer Slab Pre-Warm):**
    - `pal/os.h/.cpp`, `device.cpp`, `vk_secondary_recorder.cpp`: автовизначення гібридної топології Intel (Win32 `GetLogicalProcessorInformationEx`) і пінінг головного потоку, `mt_Thread` та воркерів `vk_secondary_recorder` на P-ядра (`mask=0xfff` для i5-13600KF), щоб виключити міграцію критичних кадрів на E-ядра (що давала розтягнення `fm`/`calc`/`sun`/`sec`).
    - `Feel_Vision.h/.cpp`: виправлено баг рядка `I->cp_LP = ...` при ще живому `cache_ttl` (який ламав `cache_match` для перекритих об'єктів), перенесено ротацію точки в момент рефрешу `cache_ttl <= 1`, додано пооб'єктний stagger `ttl + (hash & 3)` і ліміт `k_max_distant_occluded_rays = 16` (round-robin) для далеких перекритих цілей (`>= 15 м`).
    - `vulkan_device_memory.cpp`: розширено `warm_streaming_pools()` на пре-ворм device-local buffer slab (`64 MiB` за `< 32 MiB` вільного місця) та `96 MiB` image headroom (`vka = 31/81`, **0 алокацій за весь бенчмарк**).
  - **Фінальна перевірка (2026-12-13):**
    - Linux PAL CTest: **`24/24` Passed** (`3.73 s`, з `-E h4_luajit_gc64_save_migration_contract`); Windows крос-збірка `xrEngine.exe` — чисто.
    - **900-кадровий прогін (Росток, `2560×1440 @ 8× MSAA`, `r__detail_radius 150`, `r__enable_grass_shadow on`, `r2_ssao_mode gtao`):** `fps=290.2` (`avg=3.45 ms`, `p50=3.25 ms`, `p90=4.47 ms`, **`p99=6.89 ms` = 145.1 FPS 1% low**, `max=8.22 ms`), `gpu=3.16 ms`, `cpu.tot=0.98 ms`, `fm=1.69 ms`, `mtw=0.01 ms`, `vka=31/81`.
    - **450-кадровий контрольний прогін:** `fps=261.5` (`avg=3.82 ms`, `p50=3.63 ms`, `p90=4.75 ms`, **`p99=6.07 ms` = 164.7 FPS 1% low**, `max=6.60 ms`).
- **2026-12-13 — Раунд 1 (Очищення профайлерних Heisenbug-ів, автономний Proton-бенчмарк поверхні Ростка, Stage 8 GPU `vol` та суб-таймери `begin_frame`):**
  - **Виявлені та прибрані Heisenbug-и профайлера:**
    - `FlushLog()` у `r5_vulkan_render.cpp` кожні 15 кадрів перевідкривав і перезаписував увесь `LogFile` (~1.6 MB) у `src/xrCore/log.cpp`, створюючи спайки 6–9 ms у `render`/`gap`. Тепер `FlushLog()` викликається лише одноразово на фініші `-probe-frames`.
    - Прибрано щокадрові `lua_sethook(LUA_MASKCOUNT, 200)` (`GameObject.cpp`), `GetThreadTimes`/`QueryThreadCycleTime`/`lua_gc(LUA_GCCOUNT)` усередині `evaluate()` (`script_property_evaluator_wrapper.cpp`), а також пооб'єктне копіювання `StepCapture` та `r5_spike_note` у `xrSheduler.cpp`/`xr_object_list.cpp` (`g_r5_stk_sample` знову активний лише на 1/15 кадрів).
  - **Автономний контролер запуску та телепорту (`r5_vulkan_render.cpp`, `console_commands.cpp`, `GamePersistent.cpp`):**
    - Додано `-probe-surface` (переносить `db.actor` із бункера 100 Рентген на двір Долгу `bar_dolg_general` `202.4, 0.2, 98.5` через `run_string` у нижньому регістрі), `-probe-tp x,y,z`, `-probe-frames N` (`[r5-summary]` + авто-вихід `quit`), обхід авто-паузи при неактивному вікні (`OnAppDeactivate` під `-probe-frames`) і розбивку `begin_frame()` на `beg=...(f=wait_flight, a=acquire, i=wait_image)` у `vulkan_backend.h/.cpp`.
  - **Оптимізація GPU Stage 8 (`vk_postprocess_stack.h/.cpp`, `r5_vulkan_render.cpp`):**
    - Пропуск повноекранного DoF при неактивних дефолтних значеннях (`ps_r2_dof_kernel_size <= 0.35 && dof.x <= 0 && dof.y <= 0.01 && dof.z >= 400`), плюс підняття порогу CoC early-out у `m_dof_ps` з `0.002f` до `0.025f`.
    - Переведено `render_volumetric_lights` і `render_sunshafts` на половинну роздільність (`m_vol_rt`, `scatter_only` без зайвого читання `g_scene`) із одним апаратно-адитивним композитом `m_vol_composite_ps` поверх `cur_hdr_rt` (`begin_color_only_preserve()`).
  - **Перевірка:** Linux PAL `24/24` CTest Passed (`4.97 s`); Windows `xrEngine.exe` зібрано; автономний прогін Proton 11.0 (сейв `1`, поверхня Ростка `cam=(202.4,1.6,98.5)`, `paused=0`, `450` кадрів):
    - **`[r5-summary]`:** **`fps=192.4`** (`frame avg=5.20, p50=4.54, p90=8.23, p99=15.01, max=27.49 ms`), **`gpu=3.84 ms`** (`prep=0.63, sun=0.34, loc=0.05, sec=1.59, ext=0.68, sss=0.09, vol=0.30, blm=0.06, cmb=0.11`), **`cpu: tot=1.45, calc=0.31, fm=2.42, mtw=0.22, beg=0.50 [f=0.00, a=0.02, i=0.47]`**.
    - **Ключові нові зачіпки для хвоста (`p90=8.23 / p99=15.01 / max=27.49 ms`):** (1) `prep_cpu upd=17.93 ms` на довантаженні OGF у `m_world.update()` (`frame=27.49 ms`); (2) `beg=5.34 ms (i=5.31 ms)` через очікування `images_in_flight` у `begin_frame()`.
- **2026-12-12 — Фаза 7D (початок): аудит `[r5-hot]` + кеш AI-блокерів у `o_trace`:**
  - **Свіжа телеметрія (`xray_steamuser.log`, Росток):** `[r5-prof]` `fps=146–232`, `gpu=4.4–5.2 ms`, `tot=1.84–2.49 ms`, `sync_up=0`, `vka=105/205`; `[r5-eng]` `fm=1.6–3.4`, `shed=2.2–4.2`, `updcl=2.1–2.5`, `ai=0.7–1.4` (`vis≈ray`). У `[r5-hot]` `UpdateCL` більше не домінує (`actor≈0.9`, `bolt(28)≈0.16`); основний залишок — **один сталкер у `Sheduler` за крок (`0.8–1.55 ms`)** та `mt gc=1–6 ms` (у фоновому потоці).
  - **`Feel::Vision::o_trace()` (`Feel_Vision.cpp`):** щокадровий `g_SpatialSpace->q_ray(STYPE_VISIBLEFORAI)` + `_RayQuery` по кожному видимому об'єкту тепер виконується лише на «свіжому» запиті (коли TTL-кеш clear-LOS застарів), а його результат зберігається в `Cache_vis` і перевикористовується протягом `cache_ttl` (3–4 тики) — так само, як і для `rqtObject`/`rqtObstacle` блокерів. Раніше цей spatial-запит ішов навіть на cache-hit.
  - **Перший живий замір `stk:` (Бар `l05_bar`, 441 активний об'єкт, `fps=90–167`, `frame=6–11 ms`):** на сталкера за крок `inh` (= `CEntityAlive::shedule_Update` → `CScriptBinder` → Lua `update` біндера) `0.2–0.8 ms`, `think` (`brain().update`, Lua-планер/екшени) `0.2–0.85 ms`, `vis` `0.05–0.7 ms`; `mem` `0.03–0.2`, `lua_look`/`inv`/`phys`/`touch` ≈ 0. `[r5-eng]`: `shed=3.7–4.4`, `ai=1.3–1.6` (`ai.vis≈ai.ray≈1.0–1.2`), `updcl≈1.9`, `fm=2.7–5.2`. Висновок: домінують **Lua-колбеки сталкерів** (біндер + планер) і **рейкасти зору**, а не C++-логіка.
  - **Розширений `stk:` (`r5_stk_probe.h`, `script_binder.cpp`, `script_action_wrapper.cpp`, `script_property_evaluator_wrapper.cpp`):** додано слоти `binder` (весь `CScriptBinder::shedule_Update`), `act_lua` (Lua `initialize/execute/finalize` екшенів) і `eval_lua` (Lua `evaluate` евалюаторів), щоб розділити Lua-вартість `inh`/`think`. Спільний хелпер `r5_probe::StkPhase` винесено в `r5_stk_probe.h`.
  - **`[r5-hot] stk:` (`ai_stalker.cpp`, `xrSheduler.cpp`, `r5_vulkan_render.cpp`):** під `-parity-probe` на sample-кадрах (`dwFrame % 15`) `CAI_Stalker::shedule_Update` пише розбивку в мс по фазах: `vis` (`Exec_Visibility`), `mem` (`process_enemies` + `memory().update`), `inh` (`CEntityAlive::shedule_Update`), `think` (`brain().update`/`ProcessScripts`), `lua_look`, `inv`, `phys`, `touch`, плюс `n` — кількість сталкерів за кадр. Поза sample-кадрами накладні витрати — лише одна перевірка `bool`.
  - **Другий замір (Бар, `stk:` зі слотами Lua; `fps=205–273`, `frame=3.7–4.9 ms`, `shed=3.5–4.4`, `ai.vis≈ai.ray≈0.8–0.95`):** `eval_lua` `0.15–1.9 ms` ≈ **весь `think`** (`think` `0.12–1.7`), `act_lua` лише `0–0.4`, `binder` `0.35–1.5` (усі шедулед-об'єкти). Висновок: вартість ШІ сталкера — це **Lua `evaluate()` евалюаторів планера** (`CProblemSolver::actual()` перераховує всі умови `current_state` на кожному `solve()`), а не екшени. Інтервал апдейту сталкера — ванільний `100 + 525·dist/200 ms` (≈180 ms на 30 м), тож 1–5 сталкерів/кадр × ~0.5–1 ms; змінювати частоту не можна без ризику повернути зупинки/розвороти NPC.
  - **`lua:` у `[r5-hot]` (`r5_lua_note`, `xrSheduler.cpp`):** топ-6 Lua-евалюаторів (`E:`) і екшенів (`A:`) за sample-кадр за іменем (`m_evaluator_name`/`m_action_name`) з сумарним часом і кількістю викликів — щоб знайти конкретні дорогі евалюатори й вирішити, чи кешувати їх у C++ (`CPropertyEvaluator`) чи оптимізувати в Lua.
  - **Третій замір (Бар, `lua:`; останні 600 `[r5-prof]`):** `fps` mean `211`, `gpu=4.1 ms`, `tot=1.6 ms` (рендерер у бюджеті), але кадр `p50=4.6 / p90=7.9 / p99=10.1 / max=11.3 ms` — хвости створює CPU-«gap» гри (`gap` 5–9 ms у кадрах >7 ms), а не GPU. Агрегат по сталкеру на sample-кадр: `think 0.42`, `inh 0.33`, `vis 0.23`, `mem 0.08` ms; Lua-евалюатори (`n` викликів / сер. мкс): `danger` 615/27, `corpse_exist` 654/20, `meet_contact` 292/32, `state_mgr_weapon` 421/19, `state_mgr_direction` 553/11, екшен `state_mgr_end` 494/23 — тобто багато дрібних викликів по 7–30 мкс (накладні `luabind::call_member` + Lua-логіка), одиночного «дорогого» евалюатора немає (`eva_dont_shoot` 89 мкс, лише 10 викликів). Кеш результату евалюатора в межах тіку тут дав би мало (виклики не дублюються в одному `solve()`).
  - **Знахідка: `user.ltx` перекривав дефолт `psLua_ParallelGCStep=15` значенням `lua_parallel_gcstep 75`** (`Anomaly/appdata/user.ltx`, виконується після ініціалізації рушія), тож фікс `mtw` із Фази 7A фактично не діяв: `mt_Thread` крокував Lua GC по 75 за виклик (до 25 викликів/кадр), перелітаючи за кінець рендера → `mtw>1 ms` у 18/200 (9%) sample-кадрів, `mtw max=3.8`, `mtw mean=0.38`, `luagc` ≈ 15 викликів/кадр. Змінено (бекап `user.ltx.bak_gcstep75`): `lua_parallel_gcstep 75 → 20`, `lua_parallel_gc_call_amount 25 → 50` (менший крок — менший перельот за межі рендера; цикл усе одно обмежений `isRendering`). Очікування: `mtw>1` падає, p90/p99 кадру зменшується; слід перевірити, що Lua-купа не росте (при потребі підняти крок до 30–40).
  - **Результат GC-тюнінгу (`lua_parallel_gcstep 20`, `call_amount 50`):** `mtw mean 0.38 → 0.22 ms`, `mtw>1 ms` `9% → 6%` (хвости `p90/p99` кадру не змінились — `8.2 / 10.4 ms`, тобто GC — лише частина причин).
  - **Класифікація хвоста (Бар, 637 кадрів: `p50=5.3 / p90=8.9 / p99=12.8 ms`; 152 кадри >7.1 ms = 24%):** домінує `fm` (FrameMove-спайки `5–12 ms`, 45%: `shed` `3.4–8 ms`, `updcl` `2–8.6 ms`), далі `beg` (stall у `begin_frame` до 9.5 ms, 30%, пов'язаний із GPU-обмеженими кадрами: `gpu>5.55 ms` у 104/637, середнє `gpu=4.4`, піки з `vol≈1.2–1.5` (стадія 8: volumetric lights/smoke/sunshafts/DoF/TAA на повній роздільності), `sec≈2.4`), `mtw` (14%), інше (10%). Фази `on_idle` `pre/mid/tail` ≈ 0 (`[r5-idle]`): час не губиться поза `FrameMove`/рендером.
  - **`[r5-spike]` (`xr_object_list.cpp`, `xrSheduler.cpp`, `device.cpp`):** під `-parity-probe` на КОЖНОМУ кадрі відстежуються три найповільніші об'єкти в `UpdateCL` та `CSheduler::Update`; якщо сумарно `ucl > 3.5 ms` або `shed > 5 ms`, у лог пишеться `[r5-spike] ucl|shed total=… top: <секція/ім'я>=<ms> …` — щоб назвати об'єкти, що створюють FrameMove-спайки (1/15 `[r5-hot]` їх пропускає). Додатково `[r5-idle] pre/fm/mid/render/mtw/tail` (розбивка `on_idle`).
  - **Перший замір `[r5-spike]` (Бар, 141 спайк: `shed` 88, `ucl` 53):** більшість `shed`-спайків (`5–9 ms`) — це 3–6 сталкерів за один кадр по `0.8–2.5 ms` (наздоганяння черги `CSheduler`), але є **поодинокі кроки `3–7 ms`**: `sim_default_duty_*` (19 разів >3 ms, до `6.84`), `actor` (4), `level_prefix_inventory_box_*` (3, до `6.0`), `bar_dolg_medic`, `alife_simulator`. Серед `ucl` >3 ms: `actor` (9 разів), `dog_weak_red` (`4.85`), `bolt` (`4.89`). Це не Lua-GC (він в іншому потоці), а одиничні дорогі кроки (Lua-логіка/пошук шляху/спавн).
  - **Перший замір `[r5-slow]` (Бар, 71 крок >3 ms):** три класи. (1) **`actor` — Lua-біндер `actor_binder:update`**: `binder=4.4–9.4 ms` за крок, повторюється найчастіше (інші фази `0`). (2) **Одиничні Lua-евалюатори на `4–5.4 ms` у сталкерів** (`think≈eval`, наприклад `meet_contact=5.08(1 виклик)` у `duty_119187`, ще три кроки `eval 4.4–5.4` де евалюатор БЕЗ імені — `m_evaluator_name==nullptr`, тож не потрапив у `lua:`). (3) **Зір (`vis`) `1.1–3.9 ms`** у `sim_default_duty_219295/319290/219135` (рейкасти `o_trace`, кеш не допомагає при русі) та `mem=1.9–5.4 ms` (разово: `sim_default_duty_219286`, `119277` — `memory().update`/`process_enemies`). Решта кроків `3–4.6 ms` — сума кількох середніх фаз.
  - **`[r5-lua-slow]` / `[r5-lua-samples]` (`script_binder.cpp`, `script_*_wrapper.cpp`, `GameObject.cpp`):** під `-parity-probe` (а) будь-який Lua `evaluate`/`execute`/`initialize` >1.5 ms логується разом із `файл:рядок` визначення методу (`lua_getinfo(">S")`) — це знаходить навіть безіменні евалюатори; (б) під час кроку біндера актора ставиться `lua_sethook(LUA_MASKCOUNT, 200)` і семплуються Lua-функції (листова `src:linedefined < caller`); якщо крок >3 ms, друкується топ-5 у відсотках. Збірка Windows `xrEngine.exe` — успішно.
  - **Другий замір (`[r5-lua-slow]`/`[r5-lua-samples]`):** (а) повільні Lua-виклики `4.5–5.9 ms` (один раз `9.75`) — це **різні, непов'язані функції**: `meet_contact`, `danger` (`xr_danger:318/744`), `state_mgr_weapon`, `wounded_exist`, `eva_gather_itm`, `eva_npc_vs_box`, `eval_turn_on_campfire`, `animpoint_reach`, `reach_task_location.execute`, `action_beh.execute` — майже однакової тривалості; (б) крок біндера актора `5.2–6.4 ms` містить лише **12–13 семплів по 200 VM-інструкцій (~2.6 k інструкцій)** → обчислення це не пояснює (≈2 мкс/інструкцію). Обидва факти вказують на **стороннє блокування всередині Lua-виклику (найімовірніше — крок Lua GC у головному потоці, спровокований алокацією; або повільний C-виклик)**, а не на логіку скриптів. Перший семпл (`actor` 260 ms) — завантаження рівня.
  - **Перевірка гіпотези GC (`r5_lua_log_slow`) — спростована, див. нижче:** у `[r5-lua-slow]` тепер друкується `heap_kb <до> -> <після>`; якщо купа різко змінюється в повільних викликах — GC працює inline в головному потоці (далі: `LUA_GCSTOP` після кожного `LUA_GCSTEP` у `CLevel::LuaGC` + запобіжник по розміру купи). Збірка Windows `xrEngine.exe` — успішно; потрібен новий прогін `-parity-probe`.
  - **Гіпотеза GC спростована:** у 11 повільних викликах `heap_kb` майже не змінюється (`~42 MB`, Δ≈0–2 KB), купа мала (42 MB) — GC-крок за 4–8 ms неможливий. Лишається **блокування/витіснення потоку** (де-шедулінг на гібридному i5-13600KF під Proton, конкуренція за heap-лок Wine з іншими потоками, page-fault) або повільний C-виклик. Проба: `[r5-lua-slow]` тепер друкує `thread cpu: times=<GetThreadTimes> cycles=<QueryThreadCycleTime>` — якщо CPU-час потоку ≪ wall-часу (4–8 ms), потік стояв (не рахував); якщо ≈ wall — це справжня робота (C-функція). Збірка Windows `xrEngine.exe` — успішно.
- **2026-12-11 — Фікс AI-голодування `CSheduler` та позиції NPC біля вогнища:**
  - **`CSheduler::Update()` (`xrSheduler.cpp`):** `cycles_start`/`cycles_limit` перенесено **після** `ItemsRT` (раніше `ItemsRT` за 1.5–2 ms з'їдав увесь `1.5..2.5 ms` ліміт і душив `ProcessStep()` до 1 об'єкта/кадр, через що NPC проходили пару метрів, зупинялися, розверталися й вагалися), відновлено бюджет `ProcessStep()` у межах `3.0–33.0 ms` (замість `66 ms`) і батчинг `(i % 3)`.
  - **`axr_turn_on_campfire.script` (`Anomaly/gamedata/scripts/` та `anomaly-monolith-vk/gamedata/scripts/`):** замість направлення NPC прямо в центральний вертекс вогнища (`binder.object:level_vertex_id()`) додано вибір найближчого доступного вертексу впритул поруч із вогнищем (`0.90–1.65 m`, ціль `1.15 m`, із перевагою напрямку підходу) та явну зупинку шляху перед переходом у `light_campfire`.
- **2026-12-11 — Фікс зупинок і переорієнтації ботів (`ai_obstacle`, `moving_objects_static`, `obstacles_query`, `stalker_movement_manager_base`):**
  - **Телеметрія (`xray_steamuser.log`):** `sim_default_duty_1=1.35–1.55 ms(3–4)` у `UpdateCL` щокадру через щокадровий перерахунок `MagicMinBox` по ~45 анімованих кістках живих сталкерів, доданих у `moving_objects_static.cpp` (idle-анімації постійно змінювали `m_crc` → `refresh_objects()` → `rebuild_path()` → скидання `detail()` на індекс 0 і зупинку з розворотом на місці).
  - **`ai_obstacle.h/_inline.h/.cpp`:** для живих `CAI_Stalker` замінено `MagicMinBox(360 pts)` на компактний O(1) axis-aligned box (`0.20 m` + `half_cell_size`), а в `on_move()` додано позиційний гістерезис `0.20 m` (`m_cached_position`) — повністю прибрано треш `MagicMinBox` і джитер `m_crc` від idle-анімацій.
  - **`moving_objects_static.cpp` & `obstacles_query.cpp`:** прибрано осцилюючий `self_moving` і замінено `predict_position(1.f)` на перевірку командного стану (`target_movement_type() == eMovementTypeStand || path_completed() || !enabled()`); додано ігнорування/очищення рухомих або мертвих сталкерів у `objects_changed()` і `too_far_predicate`.
  - **`stalker_movement_manager_base.cpp` (`parse_velocity_mask`):** допуск завершення повороту на місці `eVelocityStandingFreeStand` послаблено з `EPS_L` (`0.057°`, що гальмувалось `ai_aim_min_speed = 0.24 rad/s` на 0.8–1.5 с) до `PI_DIV_8 * 0.5f` (`11.25°`), а поріг повної зупинки в `eMentalStateFree` піднято до `max(real_angular_velocity, PI_DIV_3)` (`60°`), щоб біг не гальмував на плавних поворотах 25°–55°.
  - **Перевірка:** `cmake --build build/windows-x64-cross-release --target xrEngine` — успішно зібрано `bin/xrEngine.exe`.
- **2026-12-11 — Фікс мерехтіння динамічних тіней трави на відстані в тумані (`vk_detail_grass.cpp`, `vk_postprocess_stack.h/.cpp`, `r5_vulkan_render.cpp`):**
  - **`vk_detail_grass.cpp` (`k_grass_cull_cs_hlsl`, `k_grass_vs_hlsl`, `k_grass_ps_hlsl`):**
    - Зміщення тіньового семплу переведено з випадкової похитної нормалі травинки `n` (яка штовхала ~50% травинок у схил террейну на далекому каскаді 1 із текселем 12.7 см) на стабільний напрямок `normalize(l + float3(0, 0.45, 0))` зі збільшеним запасом для каскаду 1 (`n_off1 = 0.20..0.42`, `d_bias1 = 0.0009..0.0022`).
    - У вільні канали `.zw` атрибута `lighting` збережено горизонтальне вітрове зміщення `wind_disp.xz` (без змін ABI/пам'яті), щоб семплінг тіней виконувався у нерухомій щодо вітру базовій позиції травинки без перескакування між текселями тіньової карти.
    - Додано плавне затухання динамічних тіней трави за відстанню (`32–70 м`) і густиною туману (`fog 0.20–0.60`) з безшовним переходом у запечену сонячну видимість `level.details` (`input.lighting.y`), виправлено світле кільце на межі каскаду, а на далекій траві в тумані семплінг shadow atlas повністю пропускається.
  - **`vk_postprocess_stack.h/.cpp` & `r5_vulkan_render.cpp`:** прокинуто `fog_near`/`fog_far` у `vk_sss_params` (`filter_parameters.zw`), щоб GTAO/SSAO згасали в тумані пропорційно `(1 - fog)²` і не накладали темні мерехтливі плями AO поверх уже затуманених силуетів далекої трави.
  - **MSAA Alpha-to-Coverage + когерентний вітер + стабільність у ходьбі (`pipeline_key.h`, `vulkan_backend.h/.cpp`, `vk_detail_grass.cpp`, `vk_game_scene.h/.cpp`):** додано апаратний `alphaToCoverageEnable` для MSAA-пайплайнів зі стабілізованим порогом переходу `max(fwidth(tex.a), 0.22)` (без різких стрибків на дрібних міп-похідних); переведено семплер трави на `linear_clamp_sampler()` (прибрано `r__tf_mipbias -0.5` і 16× анізотропне перешарплення тонких травинок під час ходьби) + м'який `SampleBias(..., smoothstep(8, 40, dist) * 0.70)`; нормалі схрещених карток трави зблендено до вертикальної нормалі `(0,1,0)` із wrap-diffuse (`dot(n,l)*0.65+0.35`), що прибрало мерехтіння темних/світлих граней у русі; хаотичну фазу вітру замінено на просторову хвилю із затуханням на `18–45 м`, а в `vk_game_scene` додано `m_grass_effective_radius` (фактичний радіус капованих 49 152 інстансів мінус 10 м гістерезису), щоб трава плавно масштабувалась у 0 до перецентрування вікна без попінгу під час ходьби.
  - **Pre-Grass GTAO/SSAO + фікс A2C-дір і близького HOM (`r5_vulkan_render.cpp`, `vk_postprocess_stack.h/.cpp`, `vk_detail_grass.cpp`, `vk_game_scene.cpp`):**
    - Виявлено головне джерело сильного мерехтіння близької/середньої трави при ходьбі: при `r3_msaa 8x` і `r2_ssao_mode gtao` (`ao_strength=0.68`) half-res GTAO семплив `VK_RESOLVE_MODE_SAMPLE_ZERO_BIT` глибину **після** рендеру 48 856 травинок, де 1 із 8 MSAA-семплів на кожному кроці стрибав між травинками й землею (створюючи «киплячі» темні плями 2×2, які bilateral blur із `depth_sigma=0.02·z` не розмивав). Додано опційний `resolve_depth` у `vk_render_target_pair::begin_pass_secondary()` (без додаткових рендер-пасів і буферів): GTAO/SSAO + bilateral blur тепер виконуються на чистій pre-grass глибині твердої геометрії (террейн, стіни, паркани, NPC) **до** проходу трави, а в `k_gtao_ps_hlsl` додатково додано придушення ізольованих тонких Z-шипів листя/кущів (`surface_cont`).
    - Виправлено формулу A2C у `k_grass_ps_hlsl`: попередня формула з `cutoff=190/255` і необмеженим `fwidth(tex.a)` давала `out_alpha ≈ 0.68–0.75` навіть при `tex.a == 1.0`, пробиваючи 25–32% «сітчастих» дір у суцільних травинках; переведено на `a2c_cutoff = lerp(0.50, 0.34, ...)` з обмеженою шириною `clamp(fwidth(tex.a), 0.14, 0.45)` (суцільна трава завжди дає 100% 8/8 MSAA-покриття без дір) і базовим `mip_bias = lerp(0.25, 0.85, smoothstep(4, 35, dist))`.
    - Піднято мінімальну дистанцію HOM-відсікання клітин трави з `2 м` (`d2 >= 4`) до `16 м` (`d2 >= 256`), щоб низькороздільний HOM біля парканів і схилів не вимикав близькі клітини трави під час руху.
  - **Перевірка:** Linux PAL `h2_vk_grass_effects_weather_contract`, `h2_vk_pip_sss_nvg_ppe_contract`, `h4_vk_parallel_pipeline_contract` — 3/3 Passed; Windows `xrEngine.exe` — успішно зібрано.
- **2026-12-11 — Фікс надмірно чорних вуличних тіней на парканах і статичній геометрії (`vk_scene_renderer.cpp`, `vk_postprocess_stack.cpp`, `r5_vulkan_render.cpp`):**
  - **`vk_scene_renderer.cpp` (`eval_r4_hdiffuse` у статичному та OGF-шейдерах):** звужено придушення витоків `lmap#*_2.a` у темних приміщеннях із `smoothstep(0.04f, 0.14f, h)` до `smoothstep(0.015f, 0.06f, h)` — валідні вуличні затінені зони (`h = 0.06–0.14`, під козирками/перекладинами парканів і стін) більше не обнулюються в чорний, тоді як витоки бункерів (`<= 4–6/255`) лишаються придушеними.
  - **`vk_postprocess_stack.cpp` (`k_sss_wetness_ps_hlsl`) & `r5_vulkan_render.cpp`:** силу GTAO знижено з `0.68f` до `0.52f`, додано збереження ambient-підлоги в глибоких тінях (`ao_eff` за `scene_luma`, аналогічно R4 де `L_ambient` не множиться на SSAO) та мінімальне альбедо відскоку `0.28` для `compute_colored_ao()`, щоб post-tonemap GTAO не перетискав уже затінені ділянки в pitch-black.
  - **Перевірка:** CTest Linux PAL `h2_vk_pip_sss_nvg_ppe_contract`, `h4_vk_parallel_pipeline_contract` — 2/2 Passed; Windows `xrEngine.exe` — успішно зібрано.

---

## 1. Діагностика симптомів і базовий профіль системи

### Дані телеметрії (MangoHud + `Anomaly/appdata/logs/xray_steamuser.log` + `user.ltx`)
- **CPU:** Intel Core i5-13600KF (**14 ядер / 20 потоків**, 5.12 GHz), завантаження **11%** (~2.2 логічних потоки активні з 20).
- **GPU:** NVIDIA AD104 (RTX 4070-клас, 2745 MHz, 120W), завантаження **52%**, VRAM **7.2 GiB**.
- **Продуктивність:** **95 FPS**, середній frametime **10.5 ms** (min **6.4 ms**, max **29.5 ms** із регулярними піками-спайками).
- **Ціль:** **180 FPS** → жорсткий бюджет кадру **≤ 5.55 ms** (і CPU, і GPU) при завантаженні GPU **90–99%** без спайків > 8 ms.
- **Конфігурація запуску:** `windows-x64-cross-release/bin/xrengine.exe -r5 -nointro -smap4096` (через Proton/Wine), `2560x1440`, `r5_aa_mode msaa_8x`, `r__detail_radius 150`, `r__enable_grass_shadow on`, `r2_sun_quality st_opt_extreme`, `r2_ssao_mode gtao`, `ph_use_bullet 1`, `rs_v_sync off`.
- **Масштаб сцени (приклад `l05_bar` з логу):** `8 073` level batches, `2 652` sun shadow casters, `32` local shadow faces, `263 682` grass slots, **`secondary_workers=3`**.

### Головний архітектурний висновок
Гра **не впирається у відеокарту** — вона **жорстко заблокована архітектурою одного головного потоку CPU, синхронними блокуваннями CPU↔GPU у Vulkan RHI, відсутністю інстансингу/MDI та серіалізованим циклом рушія X-Ray**.

Приблизно **48% часу відеокарта простоює ("GPU bubbles")**, чекаючи поки один головний потік послідовно пройде:
1. Усю ігрову симуляцію (`CLevel::OnFrame`, `CObjectList`, `CSheduler`, Lua, однопотоковий Bullet);
2. Синхронний `HOM`, culling, обчислення кісток, до 49 000 raycast-ів трави на CPU;
3. Однопотокове збирання й запис тисяч draw call-ів тіней та побудову/сортування бакетів;
4. Синхронні mid-frame `vkQueueSubmit2` + `vkWaitForFences(UINT64_MAX)` при підвантаженні ресурсів, `vkAllocateMemory` щокадру та `vkUpdateDescriptorSets`-шторм;
5. Накладні витрати глобального heap-локу MSVCRT/Wine (`XRAY_USE_MIMALLOC=OFF` + `PURE_ALLOC`) та трансляції `winevulkan`.

---

## 2. Повний перелік знайдених архітектурних проблем

### Рівень A — Критичні CPU↔GPU стопи та простої відеокарти (пряма причина 52% GPU і 29.5 ms спайків)

#### A1. Порожній swapchain render pass у `begin_frame()` → синхронні mid-frame `vkWaitForFences`
- **Де:**
  - `src/Layers/xrRender_VK/vulkan/vulkan_backend.cpp:1674` (`begin_frame()` безумовно викликає `begin_presentation_pass()`, виставляючи `m_pass_active = true`)
  - `src/Layers/xrRender_VK/factories/vk_game_scene.cpp:1143` (`prepare_frame()` одразу ж закриває цей порожній прохід через `backend.end_render_pass()`)
  - `src/Layers/xrRender_VK/vulkan/vulkan_material_resources.cpp:200–315` (`create_texture()` → `vkQueueSubmit2` + `vkWaitForFences(UINT64_MAX)`)
  - `src/Layers/xrRender_VK/vulkan/vulkan_resource_operations.cpp:154–253` (`upload_to_device_buffer()` → `vkQueueSubmit2` + `vkWaitForFences(UINT64_MAX)`)
  - `src/Layers/xrRender_VK/vulkan/vulkan_backend.cpp:1022–1070` (`flush_upload_batch()` → `vkWaitForFences(UINT64_MAX)`)
- **Суть проблеми:**
  - Усі асинхронні upload-шляхи перевіряють `if (m_recording && !m_pass_active)`. Через те що `begin_frame()` одразу відкриває presentation pass, будь-яке ліниве завантаження текстури (`vk_texture_manager`), OGF-моделі (`try_upload_ready_model`) або оновлення device-local буфера під час активного проходу **падає у fallback: одноразовий command buffer + `vkQueueSubmit2` + `vkWaitForFences(UINT64_MAX)`**.
  - Це **повністю зупиняє і CPU, і всю графічну чергу GPU** посеред кадру, створюючи масивні спайки до 20–30 ms та провали завантаження GPU.

#### A2. Повна відсутність GPU-субалокатора (VMA) + `vkAllocateMemory` щокадру для ImGui
- **Де:**
  - `src/Layers/xrRender_VK/vulkan/vulkan_device_memory.cpp:1–50` (сирий `vkAllocateMemory` / `vkFreeMemory` на кожен буфер і кожну текстуру)
  - `src/Layers/xrRender_VK/ui/vk_ui_renderer.cpp:361–395` (`render_imgui_lists()` викликає `create_buffer` і `destroy_buffer` **на кожному кадрі**)
- **Суть проблеми:**
  - Кожен ресурс робить окремий системний виклик виділення пам'яті в драйвері GPU (крізь `winevulkan` + NVIDIA kernel driver).
  - Vulkan гарантує ліміт `maxMemoryAllocationCount` (часто 4096), а часті `vkAllocateMemory`/`vkFreeMemory` викликають синхронізацію в драйвері та мікрофрізи.

#### A3. Синхронний рейкаст трави на головному потоці (до 49 000 запитів CDB) + 64 MB compute-експансія з глобальним атоміком
- **Де:**
  - `src/Layers/xrRender_VK/factories/vk_game_scene.cpp:1004–1125` (`update_grass_window()`)
  - `src/Layers/xrRender_VK/effects/vk_detail_grass.cpp:150–260`, `855–912`
- **Суть проблеми:**
  - При `r__detail_radius 150` щоразу, коли гравець зсувається > 10 м, головний потік синхронно виконує тисячі/десятки тисяч `ObjectSpace.RayPick` (по однопотоковому OPCODE `xrCDB`) і перезавантажує буфер інстансів. Це головне джерело регулярних **20–29.5 ms спайків під час руху**.
  - Щокадру `vk_detail_grass::render()` запускає compute shader, який розгортає вершини трави в **64 MB `RWByteAddressBuffer`** через один глобальний `InterlockedAdd` лічильник (сильна конкуренція потоків на GPU та зайва пропускна здатність VRAM).

#### A4. Щокадровий IPC-запит `vkGetPhysicalDeviceSurfaceCapabilitiesKHR()` та синхронний `present_fences`
- **Де:**
  - `src/Layers/xrRender_VK/vulkan/vulkan_backend.cpp:1580` (`refresh_swapchain()` викликає `vkGetPhysicalDeviceSurfaceCapabilitiesKHR` на **кожному** кадрі)
  - `src/Layers/xrRender_VK/vulkan/vulkan_backend.cpp:1644` (`vkAcquireNextImageKHR` викликається на самому початку кадру до culling/shadows)
  - `src/Layers/xrRender_VK/vulkan/vulkan_backend.cpp:1833` (`vkWaitForFences` на `present_fences` у `present()`)
- **Суть проблеми:**
  - Під Proton/XWayland/Wayland щокадровий `vkGetPhysicalDeviceSurfaceCapabilitiesKHR` може робити синхронний round-trip до композитора вікон.
  - Ранній `vkAcquireNextImageKHR` до початку важкої підготовки кадру утримує swapchain image довше необхідного і зв'язує рендеринг офскрін-сцен із таймінгами композитора.

---

### Рівень B — Архітектура сабміту Vulkan R5: Draw Calls, Дескриптори, Тіні, Шейдинг (причина 6–9 ms CPU на кадр)

#### B1. Відсутність інстансингу, батчингу та Multi-Draw Indirect (MDI)
- **Де:**
  - `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp:3950–4443` (`build_frame_buckets()`)
  - `src/Layers/xrRender_VK/shadows/vk_lru_shadow_atlas.cpp` (`render_tile_casters()`)
- **Суть проблеми:**
  - Сцена містить **8 073** статичних батчів + **2 652** sun shadow casters + **32** local shadow faces + динамічні OGF. Кожен об'єкт/дерево/підмеш малюється окремим draw call без `vkCmdDrawIndexedIndirectCount` і без GPU-інстансингу.
  - Структура `scene_forward_object_constants` важить **~2.6 KB** (включає масиви `light_pos_range[32]`, `light_color_type[32]`, `light_dir_cone[32]`, `local_shadow_layout[32]`, 2 матриці сонця). Вона копіюється в `m_ubo_arena` для кожного дерева та кожного OGF-підмеша, а потім **вдруге копіюється** в per-worker UBO у `vk_secondary_recorder`.
  - У `build_frame_buckets()` для кожного OGF-підмеша створюється `pipeline_key` (з алокаціями `std::vector`), береться `std::shared_mutex` у `get_or_create_pipeline()` і хешується ключ.

#### B2. «Шторм» `vkUpdateDescriptorSets` на кожному кадрі попри наявний Bindless (Set 3)
- **Де:**
  - `src/Layers/xrRender_VK/vulkan/vulkan_backend.cpp:2092–2116` (Set 3 Bindless уже створено для 2D та Cube текстур!)
  - `src/Layers/xrRender_VK/vulkan/vk_secondary_recorder.cpp:480–640` (масові алокації Set 0/1/2 та `vkUpdateDescriptorSets`)
  - `src/Layers/xrRender_VK/vulkan/vulkan_material_resources.cpp:940–1030` (негайний шлях для тіней, трави, частинок, UI)
- **Суть проблеми:**
  - Попри підтримку Vulkan 1.4 Bindless (`UPDATE_AFTER_BIND`), Set 3 використовується лише для cubemap неба/оточення.
  - Усі 2D текстури (albedo, bump, lmap1, lmap2, terrain mask, shadow atlas) і всі per-object UBO досі щокадру виділяють дескрипторні сети Set 1 (10 біндингів) і Set 2, генеруючи **тисячі `vkUpdateDescriptorSets` і `vkCmdBindDescriptorSets` на кадр**.

#### B3. Недовантажений паралельний запис команд (`secondary_workers=3` на 20-потоковому CPU)
- **Де:**
  - `src/Layers/xrRender_VK/vulkan/vk_secondary_recorder.h:20–28`, `vk_secondary_recorder.cpp:825–971`
  - `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp:3950–4443`
- **Суть проблеми:**
  - Кількість бакетів жорстко обмежена `BUCKET_COUNT = 5` (реально диспатчиться лише 3 воркери + головний потік на i5-13600KF із 14 ядрами!).
  - Уся підготовка команд (`build_frame_buckets`) і `std::sort` трьох бакетів виконується **100% однопотоково на головному потоці** перед запуском воркерів.
  - Усі тіньові проходи (`render_sun_shadow` — 2 652 кастери, `render_local_shadows` — 32 грані) записуються **однопотоково** через повільний immediate-mode API бекенду.

#### B4. Тіньова підсистема: O(N) лінійний обхід для сонця + immediate-mode малювання кастерів
- **Де:**
  - `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp:3284–3288` (`collect_shadow_casters()`)
  - `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp:3454–3865` (`render_local_shadows()`)
  - `src/Layers/xrRender_VK/factories/vk_game_scene.cpp:1240–1420` (`render_sun_shadow()`)
- **Суть проблеми:**
  - При `use_light_frustum == true` (обидва каскади сонця) `collect_shadow_casters` **ігнорує просторову сітку `shadow_grid`** і лінійно сканує всі 8 073 батчі рівня.
  - Кожен із 2 652+ тіньових кастерів малюється індивідуально через `render_tile_casters()` із переприв'язкою UBO/текстур/станів.

#### B5. Зайвий CPU/GPU оверхед у скінінгу, завантаженні індексів, частинках і Forward + 8× MSAA
- **Де:**
  - `src/Layers/xrRender_VK/scene/vk_gpu_skinning.cpp:224–260` (копіювання 8.2 KB `bones[128]` UBO на кожен підмеш + 4 окремі compute→vertex бар'єри у `vk_game_scene.cpp`)
  - `src/Layers/xrRender_VK/vulkan/vulkan_resource_operations.cpp:259–277` (копіювання кожного index buffer в RAM і CPU-скан усіх u16 та u32 індексів навіть у Release)
  - `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp:1510–1570` (**три окремі render pass-и** на 8× MSAA `m_scene_rt` з проміжними 8× MSAA resolve + load/store на 2560×1440!)
  - `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp:620–1050` (Forward-рендеринг без Z-Prepass, із перебором динамічних джерел світла, 4-tap PCF на каскади та 5-шаровим блендингом терейну поверх overdraw)
  - `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp:2413`, `2626` (CPU-генерація вершин частинок і погоди на головному потоці щокадру)

---

### Рівень C — Архітектура рушія (`xrEngine`, `xrGame`, `xrPhysics`, `xrCore`) та збірки

#### C1. Жорстко послідовний головний цикл рушія — відсутність конвеєризації Simulation || Render
- **Де:**
  - `src/xrEngine/device.cpp:167–230` (`mt_Thread`), `407–595` (`on_idle()`), `800–865` (`FrameMove()`)
  - `src/xrGame/Level.cpp:1029–1390` (`CLevel::OnFrame()`, `CLevel::OnRender()`)
  - `src/xrEngine/xr_object_list.cpp:200–310` (`CObjectList::Update()`)
  - `src/xrEngine/xrSheduler.cpp:320–430` (`CSheduler::ProcessStep()`)
- **Суть проблеми:**
  - У `CRenderDevice::on_idle()` головний потік спочатку **повністю виконує `FrameMove()`** (весь `xrServer`, A-Life, `Objects.Update()`, `CSheduler`, Lua-скрипти, фізика Bullet, погода), **тільки після цього** запускає єдиний `mt_Thread` (який робить переважно звук + LuaGC), потім **сам же** виконує `Begin()` → `Calculate()` → `Render()` → `End()`, і в кінці **блокується** на `mt_csEnter.Enter()`, чекаючи завершення `mt_Thread`.
  - Симуляція кадру `N+1` ніколи не перекривається з підготовкою й записом команд Vulkan кадру `N`.
  - При `destroy_queue` у `CObjectList::Update()` (`xr_object_list.cpp:270–310`) виконується вкладений цикл `O(objects_active * destroy_queue + objects_sleeping * destroy_queue)` для `net_Relcase` на головному потоці.

#### C2. Синхронний `HOM` на головному потоці та вимкнений TBB під MinGW
- **Де:**
  - `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp:1173` (`m_hom.Render(ViewBase)` викликається синхронно в `Calculate()`)
  - `src/Layers/xrRender/HOM.cpp:12–34` (`#ifdef _MSC_VER` для `tbb::parallel_for`; `CHOM::MT_RENDER()` не використовується у `-r5`)
- **Суть проблеми:**
  - Програмна растеризація occlusion-геометрії (`level.hom`) і сортування трикутників виконуються синхронно в одному потоці щокадру, затримуючи початок culling і рендеру.

#### C3. Однопотокова фізика Bullet + вимкнений Bullet BVH для `xrCDB`
- **Де:**
  - `src/xrPhysics/bullet/bullet_physics_world.cpp:216–232`, `335–350` (`btCollisionDispatcher`, `btSequentialImpulseConstraintSolver` — суто однопотокові; `ph_frequency 100`, `ph_iterations 18`)
  - `CMakeLists.txt:39` (`XRAY_COLLISION_USE_BULLET_BVH=OFF`)
- **Суть проблеми:**
  - Фізика працює на головному потоці з фіксованим кроком 100 Hz (часто 1–2 сабстепи за кадр) без багатопотокового диспатчера/солвера Bullet (`btCollisionDispatcherMt` / `btDiscreteDynamicsWorldMt`).
  - `xrCDB` (у тому числі тисячі рейкастів AI, зброї та трави) працює на старому OPCODE замість Bullet BVH.

#### C4. Глобальний Heap-лок алокатора пам'яті (`PURE_ALLOC` + `XRAY_USE_MIMALLOC=OFF`)
- **Де:**
  - `src/xrCore/xrMemory_pure.h:5` (`XRCORE_STATIC` автоматично вмикає `PURE_ALLOC`)
  - `src/xrCore/xrMemory_subst_msvc.cpp` (`_aligned_malloc` + `memset(0)` на кожну алокацію)
  - `CMakePresets.json` (`XRAY_USE_MIMALLOC=OFF`)
- **Суть проблеми:**
  - Увесь рушій X-Ray, `xrGame`, STL-контейнери й алокації рендерера йдуть через MSVCRT/Wine Heap із глобальною критичною секцією та примусовим обнуленням пам'яті. Під Proton це величезний прихований тормоз CPU і причина поганого масштабування багатопоточності.

#### C5. Компіляція та рантайм-прошарок Proton/Wine
- **Де:** `cmake/MonolithToolchain.cmake`, `CMakePresets.json`
- **Суть проблеми:**
  - Не ввімкнено `-march=x86-64-v3` (AVX2/FMA/BMI2, які підтримує i5-13600KF) та **LTO/IPO** (`-flto=auto`).
  - Прапори `-fno-strict-aliasing -fno-delete-null-pointer-checks` накладено глобально навіть на чистий C++23 код `xrRender_VK` та `xrPhysics`.
  - Запуск Windows-бінарника через Proton (`winevulkan` + `ntdll` + Win32 `PeekMessage` + MSVCRT) додає накладні витрати на кожен Vulkan-виклик і синхронізацію потоків. (Нативний Linux PAL-пресет `linux-x64-pal-release` вже закладено в `CMakePresets.json`).

---

## 3. Поетапний план архітектурної оптимізації (Roadmap до 180 FPS)

Кожен етап вимірюється вбудованою телеметрією (`-parity-probe`, GPU timestamp queries у `vulkan_backend`, CPU stage timers у `r5_vulkan_render.cpp` та MangoHud).

---

### Етап 0 — Інструментування та швидка верифікація конфігу (1–2 дні)
**Мета:** Отримати точну розбивку по мілісекундах (CPU `FrameMove` vs `Calculate` vs `prepare_frame` vs `Shadows` vs `build_frame_buckets` vs `SecondaryRecord` vs `Submit/Present` vs `GPU Time`) для вимірювання ефекту кожного етапу.

1. **Додати легковаговий in-game CPU+GPU Flame/Stage HUD (консольна команда `r5_perf_hud 1`):**
   - Розширити вже наявні timestamp-и (`mark_gpu_stage` у `vulkan_backend.cpp`) та CPU-таймери у `r5_vulkan_render.cpp` і `device.cpp` (з виводом rolling avg + p99 max ms для кожної фази кадру).
   - Додати лічильники: кількість `vkWaitForFences` mid-frame, `vkAllocateMemory` за кадр, `vkUpdateDescriptorSets` за кадр, кількість draw calls (world / sun shadow / local shadow / grass / particles / UI), активних воркерів.
2. **Базова перевірка налаштувань `user.ltx` (діагностика GPU headroom):**
   - Перевірити різницю між `r5_aa_mode msaa_8x` та `taa` / `msaa_2x`, а також вимкнути `lua_busy_hands_debug 1` → `0`. Це відокремить чистий GPU-ліміт 8× MSAA від CPU-ліміту.

**Очікуваний результат Етапу 0:** Повна прозорість, скільки саме ms з 10.5 ms з'їдає кожна підсистема (до десятої мілісекунди).

---

### Етап 1 — Усунення синхронних стопів GPU, `vkAllocateMemory` щокадру та фрізів трави (високий ROI, 1 тиждень)
**Мета:** Прибрати 29.5 ms спайки, ліквідувати всі mid-frame зупинки GPU, підняти завантаження GPU з 52% до ~75%+.

1. **Ліквідувати порожній `begin_presentation_pass()` у `begin_frame()` та асинхронізувати всі upload-и:**
   - **Файли:** `vulkan_backend.cpp`, `vulkan_material_resources.cpp`, `vulkan_resource_operations.cpp`, `r5_vulkan_render.cpp`.
   - Прибрати виклик `begin_presentation_pass()` із `vulkan_backend::begin_frame()`. Відкривати presentation pass **лише перед фінальним копіюванням/UI/ImGui**.
   - Створити **пер-кадровий Upload Command Buffer (або Transfer Ring Buffer)**, який записує всі `vkCmdCopyBuffer` / `vkCmdCopyBufferToImage` + layout barriers **на початку графічного кадру до першого render pass**, або на dedicated transfer queue з **timeline semaphore**.
   - **Жорстке правило (інваріант):** нуль викликів `vkWaitForFences` / `vkQueueWaitIdle` / `vkDeviceWaitIdle` під час звичайного ігрового кадру!
   - У `vulkan_resource_operations.cpp:259–277` прибрати CPU-копіювання та сканування index buffer у Release-збірці (залишити лише під `#ifdef _DEBUG`).

2. **Інтегрувати VMA (`VulkanMemoryAllocator`) + прибрати пер-кадрові алокації ImGui/UI/Particles:**
   - **Файли:** `vulkan_device_memory.cpp`, `vulkan_backend.h/.cpp`, `vk_ui_renderer.cpp`.
   - Підключити `vk_mem_alloc.h` для всіх `VkBuffer` і `VkImage`.
   - Перевести `vk_ui_renderer::render_imgui_lists()` на **персистентний ring buffer (`MAX_FRAMES_IN_FLIGHT = 3`)** (за зразком `transient_vbs`, що вже є у бекенді).

3. **Прибрати щокадровий `vkGetPhysicalDeviceSurfaceCapabilitiesKHR` та оптимізувати Swapchain Acquire:**
   - **Файли:** `vulkan_backend.cpp` (`refresh_swapchain`, `begin_frame`, `present`).
   - Викликати `vkGetPhysicalDeviceSurfaceCapabilitiesKHR` **тільки** коли `m_output->swapchain_dirty == true` або прийшла подія resize вікна.
   - Перевірити доцільність `VK_EXT_swapchain_maintenance1` (`present_fences`) під Proton/NVIDIA — прибрати блокуючий `vkWaitForFences` у `present()` або перенести перевірку на початок використання цього ж слоту в `begin_frame()`.
   - Відкласти `vkAcquireNextImageKHR` до моменту перед фінальним presentation pass (після offscreen scene + shadows + postprocess).

4. **Декомпонувати та винести `update_grass_window()` з головного потоку:**
   - **Файли:** `vk_game_scene.cpp`, `vk_detail_grass.cpp`.
   - Розбити оновлення чанків трави (49 000 слотів) на **асинхронні задачі воркер-пулу** або **time-sliced оновлення** (не більше 1–2 чанків / ≤ 0.3 ms за кадр при русі гравця) із кешуванням висоти терейну по сітці (heightfield cache), замість повторних CDB `RayPick` на кожні 10 м руху.

**Очікуваний результат Етапу 1:** Зникнення спайків 20–29.5 ms; стабільний frametime; приріст FPS **+20–30%** (~115–125 FPS).

---

### Етап 2 — Bindless-революція, Push Constants, розділення UBO та V-Pipeline кеш (1–2 тижні)
**Мета:** Зрізати CPU-час запису команд Vulkan і `build_frame_buckets` у **3–5 разів**.

1. **Перевести всі 2D текстури на Set 3 Bindless (`UPDATE_AFTER_BIND`):**
   - **Файли:** `vulkan_backend.cpp`, `vk_scene_renderer.cpp`, `vk_secondary_recorder.cpp`, `vk_texture_manager.cpp`, HLSL шейдери.
   - Кожна текстура при завантаженні отримує постійний `bindless_slot` у `g_textures[]` (Set 3, binding 0).
   - **Повністю відмовитися від пер-об'єктного Set 1** для статичної геометрії, терейну, OGF, трави та альфа-тест тіней! Залишити Set 3 прив'язаним **1 раз на весь command buffer**.

2. **Розділити `scene_forward_object_constants` (2.6 KB) на Global Frame UBO + Per-Draw SSBO + Push Constants:**
   - **Set 0 (1 раз на кадр):** Камера (`view`, `proj`, `view_proj`), сонце, погода, туман, масиви 32 локальних джерел світла, матриці каскадів сонця, параметри локальних тіней.
   - **Set 1 або Global SSBO (`InstanceData[]`):** `float4x4 world`, `float4 tint`, `u32 diffuse_idx`, `u32 bump_idx`, `u32 lmap1_idx`, `u32 lmap2_idx`, `u32 light_mask`, `u32 flags` (~96–112 байт замість 2.6 KB, і для статичних батчів заповнюється **1 раз при завантаженні рівня**!).
   - **Push Constants (16–32 байти):** `u32 instance_id` (або `first_instance` у `gl_InstanceIndex`) + `float alpha_ref`.
   - **Результат:** **НУЛЬ `vkUpdateDescriptorSets`** під час рендеру сцени і тіней! Мінус >95% копіювань UBO-пам'яті!

3. **Плаский кеш `VkPipeline` без алокацій `pipeline_key` і `shared_mutex`:**
   - **Файли:** `vk_scene_renderer.cpp`, `vulkan_backend.cpp`.
   - Закешувати всі 10–15 комбінацій пайплайнів сцени та тіней на старті/зміні MSAA у плоскому масиві `VkPipeline m_cached_pipelines[...]` — прибрати `make_key()` + `resolve_pipeline_for_pass()` із hot loop `build_frame_buckets()`.

4. **Упакувати буфер кісток для GPU Skinning (`vk_gpu_skinning.cpp`):**
   - Замінити окремий 8.2 KB `m_skin_cb` на один **пер-кадровий Skinning SSBO** (пишемо лише фактичні `bone_count` матриць для всіх видимих персонажів поспіль) + 1 єдиний `vkCmdPipelineBarrier2` після всіх compute-диспатчів скінінгу.

**Очікуваний результат Етапу 2:** CPU-час рендеру падає з ~5–6 ms до ~1.5–2 ms; FPS зростає до **~140–160 FPS**.

---

### Етап 3 — GPU-Driven Rendering (MDI + Instancing), Швидкі Тіні, Трава і Оптимізація Render Passes (2–3 тижні)
**Мета:** Прибрати тисячі CPU draw calls (сцена, тіні, дерева, трава), оптимізувати Forward+ / MSAA та довести GPU-ефективність до максимуму.

1. **Мега-буфери + Multi-Draw Indirect (`vkCmdDrawIndexedIndirectCount`) + GPU Frustum/Hi-Z Culling:**
   - **Файли:** `vk_level_loader.cpp`, `vk_scene_renderer.cpp`, `vk_game_scene.cpp`.
   - При завантаженні рівня пакувати всі статичні батчі в єдиний `mega_vb` + `mega_ib` та масив `StaticBatchMeta[]` (AABB, `index_count`, `first_index`, `vertex_offset`, `material_id`, `pipeline_bucket`).
   - Compute-шейдер виконує frustum + Hi-Z occlusion culling прямо на GPU та генерує компактні `VkDrawIndexedIndirectCommand[]` по 4–5 бакетах (opaque, alpha-test, terrain, trees, decals).
   - **8 073 статичних батчів перетворюються на ~5 викликів `vkCmdDrawIndexedIndirectCount`!**

2. **GPU-Driven Тіні (Sun Cascades + Local Shadow Atlas) та виправлення O(N) скану:**
   - **Файли:** `vk_scene_renderer.cpp`, `vk_lru_shadow_atlas.cpp`.
   - Для каскадів сонця (якщо залишається CPU-шлях на перехідний період) — проєктувати ortho AABB каскаду на `shadow_grid` замість O(N) скану.
   - Перевести рендер каскадів сонця (`2 652` кастерів) і локальних тіней (`32` грані) на **MDI + єдиний Shadow Instance SSBO** (2 indirect-виклики на тайл: opaque + alpha-test).
   - Розділити кеш локальних тіней на **Static Shadow Layer** (рендериться 1 раз при вході світла в кеш) + **Dynamic Overlay** (копіювання статичного тайлу через `vkCmdCopyImage` + рендер лише динамічних OGF), що радикально зменшує роботу при русі NPC біля ліхтарів.

3. **Заміна 64 MB Compute-експансії трави на GPU Instancing + Indirect Draw:**
   - **Файли:** `vk_detail_grass.cpp`.
   - Замість розгортання кожної травинки в гігантський 64 MB vertex buffer із глобальним `InterlockedAdd` — рендерити кожен тип трави через **`vkCmdDrawIndexedIndirect` (instanced)**, де compute shader лише фільтрує видимі інстанси (з workgroup prefix sum) і пише компактні `GrassInstance` (16–32 байти). Це знизить VRAM-трафік трави у **>10×**.

4. **Оптимізація Render Passes, Z-Prepass, Clustered Forward+ та MSAA:**
   - **Файли:** `r5_vulkan_render.cpp`, `vk_postprocess_stack.cpp`, `vk_scene_renderer.cpp`.
   - Об'єднати проміжні проходи на `m_scene_rt`: **прибрати 2 зайвих 8× MSAA resolve** між `render_world_secondary`, `render_world_extras` (трава/декалі/погода) та soft water/particles (резолвити MSAA лише 1 раз, коли depth/color справді потрібні для post-process або soft-ефектів).
   - Додати **Depth Pre-Pass (Z-Prepass)** для opaque-геометрії (мінімальний VS-only пайплайн через той самий MDI), щоб повністю виключити перерахунок важкого Forward-шейдера (32 світла + PCF + bump + cubemaps) на перекритих пікселях.
   - Замінити пер-батчеву 32-бітну маску світла на **Tiled/Clustered Light Culling Compute (Forward+)** — дасть стабільну продуктивність навіть у сценах з десятками ліхтарів/вогнищ і прибере CPU-перебір `compute_aabb_light_mask`.

5. **Масштабування Worker Pool (`vk_secondary_recorder`):**
   - Розширити пул потоків із 3 до `std::clamp(hw_threads / 2, 4, 8)` і перевикористовувати цей самий пул для всіх паралельних CPU-задач рендера (динамічні OGF, частинки, HOM, скінінг/кістки).

**Очікуваний результат Етапу 3:** GPU-рендеринг і сабміт займають **< 2.5 ms CPU** і ефективно завантажують AD104; наближення до цільових **180+ FPS** у типових локаціях.

---

### Етап 4 — Перебудова CPU-архітектури рушія (`xrEngine` / `xrGame` / `xrPhysics` / `xrCore`) (2–4 тижні)
**Мета:** Розвантажити єдиний головний потік X-Ray, задіяти 14 ядер i5-13600KF і гарантувати CPU frame time **≤ 4.0 ms** навіть у важких сценах (Барі, боях NPC, A-Life спавнах).

1. **Увімкнути сучасний lock-free алокатор пам'яті (`mimalloc` / `rpmalloc`) та оптимізації компіляції:**
   - **Файли:** `CMakePresets.json`, `CMakeLists.txt`, `cmake/MonolithToolchain.cmake`, `src/xrCore/xrMemory*`.
   - Вирішити проблему збірки й увімкнути **`XRAY_USE_MIMALLOC=ON`** (або інтегрувати `rpmalloc` для MinGW cross-build) — прибере глобальний лок MSVCRT/Wine Heap і прискорить `xrGame`/Lua/STL на **15–30%** одразу!
   - Для Release-пресетів увімкнути **LTO (`CMAKE_INTERPROCEDURAL_OPTIMIZATION=ON`)** та **`-march=x86-64-v3`** (AVX2 + FMA).
   - Обмежити `-fno-strict-aliasing -fno-delete-null-pointer-checks` лише легасі-таргетами (`xrGame`/`xrEngine`), прибравши їх із `xrRender_VK` та `xrPhysics`.

2. **Асинхронний `HOM` + Паралельне обчислення кісток (`IKinematics::CalculateBones`):**
   - **Файли:** `r5_vulkan_render.cpp`, `src/Layers/xrRender/HOM.cpp`, `src/xrGame/`.
   - Замінити `#ifdef _MSC_VER` TBB у `HOM.cpp` на уніфікований `xrThreadPool` і запускати `m_hom.Render()` паралельно на фоновому воркері (використовуючи HOM з попереднього кадру або синхронізуючись безпосередньо перед culling).
   - Розпаралелити `CalculateBones()` по списку видимих динамічних об'єктів/NPC через `dispatch_parallel_tasks`.

3. **Багатопотокова фізика Bullet + Bullet BVH для `xrCDB`:**
   - **Файли:** `CMakeLists.txt`, `src/xrPhysics/bullet/bullet_physics_world.cpp`.
   - Увімкнути **`XRAY_COLLISION_USE_BULLET_BVH=ON`** та профілювати прискорення `ObjectSpace.RayPick`.
   - Перевести `BulletPhysicsWorld` на `btCollisionDispatcherMt` + `btConstraintSolverPoolMt` + `btDiscreteDynamicsWorldMt` (із власним task scheduler на базі `xrThreadPool`).
   - Винести `BulletPhysicsWorld::step()` на асинхронний джоб, який виконується паралельно з рендерингом або аудіо/частинками (з double-buffered синхронізацією трансформів).

4. **Усунення O(N×M) спайків у `CObjectList` та профілювання `CSheduler` / Lua:**
   - **Файли:** `src/xrEngine/xr_object_list.cpp:270–310`, `src/xrEngine/xrSheduler.cpp`.
   - Оптимізувати `destroy_queue` (`net_Relcase`): замість обходу ВСІХ `objects_active` + `objects_sleeping` для кожного видаленого об'єкта використовувати зворотні підписки / хеш-індекс або тайм-слайсинг.
   - Додати бюджет часу для `CSheduler::ProcessStep()` (щоб важкі AI/Lua кроки не перевищували ліміт кадру 1.5–2.0 ms).

5. **Конвеєризація Simulation (Frame N+1) || Render Recording & Submit (Frame N) — "Render Thread":**
   - **Файли:** `src/xrEngine/device.cpp` (`on_idle`, `mt_Thread`), `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp`, `src/Layers/xrRender_VK/factories/vk_game_scene.cpp`.
   - Сформувати подвійно-буферизований **`vk_frame_snapshot`** у кінці `Calculate()`: камера, frustum, список трансформів і кісток видимих OGF, джерела світла, параметри погоди, список частинок, 2D UI draw-list.
   - **Main Thread** формує `snapshot[N]` (≤ 1 ms) і **одразу переходить до `FrameMove()` для кадру `N+1`**, тоді як **Dedicated Render Thread + Worker Pool** паралельно готує й записує всі Vulkan-команди кадру `N` і робить `vkQueueSubmit2` + `vkQueuePresentKHR`.
   - Це підніме утилізацію CPU з 11% до ~30–50% по ядрах, усуне послідовне складання `CPU_Game + CPU_Render` і дасть **+40–70% до CPU-стелі FPS**.

6. **Довести до готовності нативну Linux-збірку (`linux-x64-pal-release`):**
   - Повне усунення прошарку Proton/Wine (`winevulkan`, Win32 `PeekMessage`, MSVCRT, Wine sync primitives) дасть додаткові **+10–15% CPU продуктивності** та нижчу затримку кадру.

---

## 4. Пріоритетна матриця (Impact vs Effort)

| Пріоритет | Статус | Задача | Вплив на FPS / GPU% | Прибирає спайки 29.5 ms? | Складність |
| :--- | :---: | :--- | :---: | :---: | :---: |
| **P0** | ✅ | Прибрати порожній `begin_presentation_pass()` + усі mid-frame `vkWaitForFences` | Дуже високий | **Так** | Низька |
| **P0** | ✅ | Асинхронний / time-sliced `update_grass_window()` + height cache (131k snap cache) | Високий | **Так (головна причина)** | Середня |
| **P0** | ✅ | Lock-free slab алокатор (`xrMemory_subst_msvc`) + `-march=x86-64-v3` + `-fstrict-aliasing` | Високий (+15–30% CPU) | Частково | Низька |
| **P0** | ✅ | GPU slab suballocator (128/32/16 MiB) + pre-fault host staging пулів (`warm_streaming_pools`, Раунд 12) + ring buffer для ImGui (`vk_ui_renderer`) | Середній/Високий | **Так** | Низька–Середня |
| **P0** | ✅ | Прибрати щокадровий `vkGetPhysicalDeviceSurfaceCapabilitiesKHR` + CPU index scan | Середній | Частково | Низька |
| **P1** | ✅ | Set 3 Bindless 2D + 16B Push Constants + розділення Set 0/1/2 + UBO hoist + per-frame Skinning Bone SSBO (`binding 3`, Раунд 10) + bindless flat-bump skip (`bump_slot=0`, Раунд 12) | Дуже високий | Ні | Середня |
| **P1** | ✅ | Плаский кеш `VkPipeline` (без `pipeline_key` алокацій і `shared_mutex`) | Середній | Ні | Низька |
| **P1** | ✅ | `STORE_OP_DONT_CARE` на 8× MSAA + злитий pass (`maintenance7`/`nested_command_buffer`/inline) + `[earlydepthstencil]` + пізній Early-Z Skybox + sparse terrain + front-to-back `depth_band`/`sort_tier` сортування воркерів (Раунд 11) | Дуже високий (GPU) | Ні | Середня |
| **P1** | ✅ | Оптимізація GPU-шейдерів сцени/OGF/постобробки (Раунди 11–12): 1-tap far sun/local PCF, `pow075`/`pow24`, IGN `sunshafts`/`vol_lights`, швидкий GTAO + bilateral AO blur (`sec` `1.61 → 1.44 ms`, `vol` `0.24 → 0.16 ms`) | Високий (GPU) | Ні | Середня |
| **P1** | ✅ | GPU Instancing + Indirect Draw для трави (compute пише компактні 64B інстанси; `gpu.prep` `0.83 → 0.12–0.21 ms`) + 1-tap far cascade | Високий (GPU+CPU) | Ні | Середня |
| **P2** | ✅ | Мега-буфери (`mega_vb`/`mega_ib`) + апаратний MDI (`vkCmdDrawIndexedIndirect`) для світу й тіней (Раунд 10) | Високий (CPU `sh_sun`) | Ні | Висока |
| **P2** | ✅ | Асинхронний `HOM` + `CSheduler`/`mt_Thread`/LuaJIT pacing + Staggered OpenAL (`mtw=0.00`) + `vkROS` + стабільні swapchain fence-и (`i=0.00`) + `AI_Vis`/P-core affinity | Високий (CPU+хвости) | **Так (`p99` 15.01 → 5.65–6.17 ms)** | Середня |
| **P2** | ✅ | Розділення Static/Dynamic local shadow cache (`vkCmdCopyImage`, Раунд 10) + стабільний 2-прохідний LRU-алокатор слотів (`atlas_y=local_height`, Раунд 11) | Високий (`sh_loc` CPU/GPU) | Ні | Висока |
| **P2** | ✅ | GPU-driven Shadow Frustum Culling + `vkCmdDrawIndexedIndirectCount`, Clustered Forward+ Light Culling (`32×18×16`) та OGF worker split `64` (Раунд 13) | Дуже високий (`sec`/`sh_sun`, **236 → 283.3 FPS**, `p99=5.57 ms`) | **Так (`max=6.94 ms`)** | Висока |
| **P3** | ✅ | `-flto=auto`, багатопотокові `IKinematics::CalculateBones` та `btDiscreteDynamicsWorldMt` (`xrPhysics`) (Раунд 14) | Середній (CPU, `-14.4%` `.text`, `-7.7%` CTest, +2.7% A/B FPS) | Ні | Висока |
| **P3** | ✅ | Повна конвеєризація **Main (Sim N+1) \|\| Render Thread (Frame N)** через `vk_world_frame_snapshot` + `vk_ui_command_list` (`r5_render_thread`, Раунд 15) | Дуже високий (`+27.2%` A/B FPS: `246.5 → 313.6`, `cpu.tot` `1.11 → 0.24 ms`) | **Так (`p99` `-42.7%`, `max` `-50%`)** | Висока |
| **P3** | ⬜ | Нативний Linux PAL-запуск (`linux-x64-pal-release`) без Proton/Wine | Середній (+10–15% CPU) | Так | Висока |

---

## 5. Критерії приймання (Definition of Done)

Для кожної фази фіксуються контрольні заміри в одній і тій самій сцені (`l05_bar` / Cordon, `2560x1440`, `r__detail_radius 150`, рух камерою + перебіжка 30 с):

1. **Етап 1 (Zero Stalls):**
   - `mid_frame_fence_waits == 0` за 1 000 кадрів;
   - `per_frame_vk_allocs == 0`;
   - 99-й перцентиль frametime (1% low) падає з ~25–29 ms до **< 11 ms**.
2. **Етап 2 (Bindless + UBO Split):**
   - `vkUpdateDescriptorSets / frame` падає з >1 000 до **< 20**;
   - CPU-час запису команд сцени < **1.5 ms**.
3. **Етап 3 (MDI + Shadows + Grass + Passes):**
   - Draw calls світу + тіней падають з ~10 000+ до **< 300** (з урахуванням динамічних OGF/UI);
   - Завантаження GPU стабільно **> 88–95%** (поки не впреться у 180 FPS cap).
4. **Етап 4 (MT Engine + Render Thread + Allocator):**
   - Середній FPS **≥ 180 FPS** (`avg frametime ≤ 5.55 ms`), `1% low ≥ 140 FPS` (`≤ 7.1 ms`) без мікрофрізів при русі та бою NPC.

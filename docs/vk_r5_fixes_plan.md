# План виправлення 4 проблем у `xrRender_VK` (`-r5`) та `xrGame`

Продовження робіт із чату Antigravity **`X-Ray Monolith Modification Plan`** (`266a87f2-226e-43e8-a24f-da636402e85a`).

---

## Огляд проблем та першопричин

| # | Проблема | Першопричина | Статус |
|---|----------|--------------|--------|
| 1 | **Виліт (Access Violation `0xC0000005`)** на останньому запуску `terrain-final.exe` | `CStateMonsterAttackOnRun<CCat>::critical_finalize()` викликає `set_override_animation()` з дефолтним `anim = eAnimUndefined (0xFFFFFFFF)`, після чого `CControlAnimationBase::set_override_animation()` індексує `m_anim_storage[0xFFFFFFFF]` без перевірки меж/сентинелу. | [x] |
| 2 | **Skybox дуже низької роздільної здатності / розмитий** | `vk_scene_renderer.cpp` рендерить небо на повному кубі `[-50, +50]` із `o.dir = input.pos`, тоді як кубмапи X-Ray (`textures_sky.db0`) створені для **half-box** (`hbox_verts`/`hbox_faces` із `dxEnvironmentRender.cpp`), де горизонт `pos.y = 0` мапиться на `tc.y = -1.0`. Нижня деталізована половина бічних граней опиняється під землею, а верхня розтягується у 2× по вертикалі. | [x] |
| 3 | **Краплі крові з поранених NPC виглядають як сірий квадрат** | `vkWallMarkArrayImpl::GenerateWallmark()` повертає порожній `wm_shader()`, а `vkRender::add_StaticWallmark()` ігнорує `IWallMarkArray*`/`wm_shader`, жорстко підставляючи `scorch = {0.14, 0.13, 0.12, 0.78}` і `RHI_INVALID_HANDLE` (біла 1×1 текстура). Крім того, `wm_blood_drop_1..4.dds` (DXT3) розраховані на R4 `MUL_2X` блендинг (`0.5` = прозорий). | [x] |
| 4 | **Гравітаційні аномалії виглядають як райдужні «бензинові плями»** | `render_live_particles()` не має distortion-пасу і малює 167 ефектів із шейдером `particles\xdistort` (normal-map текстури `pfx_dist2/3.dds`) напряму в колірний буфер `m_scene_rt`. Також `vk_scene_renderer.cpp` класифікує `xdistort`-меші як `transparent`. У R4 ці ефекти пишуться в окремий distortion RT і застосовуються в постпроцесі як безколірне заломлення екрана (`def_distort = 0.05`). | [x] |

---

## Етап 1. Виправлення крашу в `xrGame` (`set_override_animation`)

**Файли:**
- `src/xrGame/ai/monsters/control_animation_base_update.cpp`
- `src/xrGame/ai/monsters/states/monster_state_attack_on_run_inline.h`

**Задачі:**
- [x] У `CControlAnimationBase::set_override_animation(EMotionAnim anim, u32 index)`:
  - Якщо `anim == eAnimUndefined`, викликати `clear_override_animation()` і повернутись.
  - Додати перевірку меж: `if (static_cast<size_t>(anim) >= m_anim_storage.size() || !m_anim_storage[anim]) return;`.
- [x] У `CControlAnimationBase::set_override_animation_script(EMotionAnim anim, u32 index)`:
  - Аналогічно обробити `anim == eAnimUndefined` (`clear_override_animation()`) і перевірити межі `static_cast<size_t>(anim) >= m_anim_storage.size()`.
- [x] У `CStateMonsterAttackOnRun::finalize()` та `critical_finalize()` (`monster_state_attack_on_run_inline.h:608-619`) явно викликати `object->anim().clear_override_animation()` (або перевірити інші виклики `set_override_animation()` у кодовій базі).

---

## Етап 2. Виправлення роздільної здатності Skybox (X-Ray Half-Box)

**Файли:**
- `src/Layers/xrRender_VK/scene/vk_scene_renderer.h`
- `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp`
- `src/Layers/xrRender_VK/effects/vk_detail_grass.cpp`

**Задачі:**
- [x] Замінити геометрію скайбокса (`m_cube_vb` / `m_cube_ib`) на X-Ray half-box (`hbox_verts` — 12 вершин із окремими `pos` (`float3`) та `dir` (`float3`), `hbox_faces` — 60 індексів, як у `dxEnvironmentRender.cpp:15-59`), з окремим `m_clouds_layout` для хмар.
- [x] Оновити `k_sky_vs_hlsl`:
  - Приймати окремі атрибути `POSITION` та `TEXCOORD0` (напрямок вибірки кубмапи).
  - Виставляти глибину рівно на far plane (`o.pos.z = o.pos.w * 0.9999f`).
  - Перевірити знак обертання `sky_rotation` (відповідність R4).
- [x] Оновити `k_sky_ps_hlsl`:
  - Використовувати `SampleLevel(g_sky_sampler, dir, 0.0f)` для вибірки з mip 0 без надмірного блуру від екранних деривативів на ребрах half-box.
- [x] Оновити `apply_r4_fog_tonemap_skyblend` (у `vk_scene_renderer.cpp` та `vk_detail_grass.cpp`): напрямок `ray` перемаплено в `hbox_ray`, щоб не було шва між далеким туманом і скайбоксом.

---

## Етап 3. Виправлення крапель крові та статичних wallmarks

**Файли:**
- `src/Layers/xrRender_VK/factories/vk_factories.h`
- `src/Layers/xrRender_VK/factories/vk_factories.cpp`
- `src/Layers/xrRender_VK/effects/vk_particles_wallmarks.h`
- `src/Layers/xrRender_VK/effects/vk_particles_wallmarks.cpp`
- `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp`

**Задачі:**
- [x] У `vkWallMarkArrayImpl` (`vk_factories.h/.cpp`):
  - Зберігати текстуру та ім'я текстури/шейдера з lazy-завантаженням DDS із VFS.
  - Реалізувати коректне повернення `wm_shader` з `GenerateWallmark()` та `pick_random_texture()`.
- [x] У `vkRender::add_StaticWallmark` (`r5_vulkan_render.cpp`):
  - Підтримати всі 3 перевантаження (`IWallMarkArray*` і `wm_shader`), діставати реальну текстуру (`rhi_texture_handle`) замість `RHI_INVALID_HANDLE` і фіксованого `scorch`.
  - Передавати коректні `life_time` (TTL), випадковий кут обертання (`rotation`), білий tint (`{1, 1, 1, 1}`) та `mul_2x = true`.
- [x] У `vk_wallmark_system` / `vk_effects_renderer` (`vk_particles_wallmarks.h/.cpp`):
  - Додати підтримку R4-режиму блендингу **`MUL_2X`** (`dest_color` / `src_color`, `op = add`), де `0.5` є нейтральною прозорістю.
  - У `k_fx_ps_hlsl` для `MUL_2X` маскувати краї через `lerp(0.5, tex.rgb * input.color.rgb, saturate(tex.a * input.color.a))` (прибирає сірий квадратний ореол від DXT3 `123/255` на краях `wm_blood_drop_*.dds` і коректно працює з DXT1 `wm_bullet_*`).
  - Підтримати батчинг за `(texture, mul_2x)` із зворотною сумісністю для `h2_vk_grass_effects_weather_contract`.

---

## Етап 4. Виправлення гравітаційних аномалій (Screen-Space Distortion Pass)

**Файли:**
- `src/Layers/xrRender_VK/vulkan/material_contract.cpp`
- `src/Layers/xrRender_VK/vulkan/vulkan_material_resources.cpp`
- `src/Layers/xrRender_VK/effects/vk_particles_wallmarks.h`
- `src/Layers/xrRender_VK/effects/vk_particles_wallmarks.cpp`
- `src/Layers/xrRender_VK/postprocess/vk_postprocess_stack.h`
- `src/Layers/xrRender_VK/postprocess/vk_postprocess_stack.cpp`
- `src/Layers/xrRender_VK/scene/vk_scene_renderer.cpp`
- `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp`

**Задачі:**
- [x] Детектувати distortion-ефекти (`xdistort` / `distort` у назві шейдера або `pfx_dist` у текстурі) під час збору live-частинок у `render_live_particles()` (`r5_vulkan_render.cpp`) та перенести `xdistort` у `skip` у класифікації мешів (`vk_scene_renderer.cpp`), щоб вони **не малювались у колірний буфер `m_scene_rt`**.
- [x] Додати окремий distortion render target `m_distort_rt` (`r8g8b8a8_unorm`, розмір екрана, очищується в нейтральний `(127/255, 127/255, 0, 0)`), який рендериться лише коли `m_distort_batches` не порожній (zero-cost коли distortion-частинок немає).
- [x] Додати distortion-пайплайн (`vk_fx_blend_mode::distort`) і шейдер у `vk_effects_renderer` (`vk_particles_wallmarks.cpp`):
  - Глибинний тест із `m_scene_rt.depth_handle()` через `begin_pass_with_read_only_depth` (`depthWrite = false`).
  - Піксельний шейдер за референсом R4 `shaders/r3/particle_distort.ps`: `factor = saturate(tex.a * dot(input.color.rgb, 1/3))`, вихід `float4(tex.rg, 0.0, factor)` із альфа-блендингом `SrcAlpha / InvSrcAlpha` поверх нейтрального `127/255`.
- [x] Оновити `render_r4_combine2` + `m_r4_combine2_ps` (`vk_postprocess_stack.h/.cpp`):
  - Читати `m_scene_rt` + `m_distort_rt` (`binding(3, 1)`) + `m_scene_rt.depth_handle()` (`binding(4, 1)` через `.Load(int3(...))`, щоб не використовувати лінійний семплер на `D32_SFLOAT`).
  - Обчислювати зсув UV `offset = (dist.rg - 127.0/255.0) * 0.05` (`def_distort = 0.05`) із depth-відсіюванням переднього плану та zero-cost bypass, коли `distort_tex == RHI_INVALID_HANDLE`.

---

## Етап 5. Валідація та тестування

- [x] Зібрати та прогнати Linux unit/render тести (`build/linux-x64-pal-release`, `ctest`) — **18/18 passed** (додано регресійні перевірки у `tests/h2_vk_pip_sss_nvg_ppe_contract.cpp` для `begin_pass_with_read_only_depth` + `render_r4_combine2` з `D32_SFLOAT` depth/distortion та у `tests/h2_vk_grass_effects_weather_contract.cpp` для `MUL_2X` blood wallmark без ореолу). *(Примітка: `VK_LAYER_KHRONOS_validation` недоступний у поточному Linux-середовищі, тести виконано на Lavapipe `llvmpipe`.)*
- [x] Зібрати Windows cross-compile (`build/windows-x64-cross-release`) — `xrEngine.exe` (`build/windows-x64-cross-release/bin/xrEngine.exe`, 76 МБ) зібрано без помилок.
- [ ] In-game перевірка на Кордоні (село новачків) з оновленим `xrEngine.exe` — перевірити гравітаційні аномалії, краплі крові NPC, чіткість скайбоксу та відсутність крашів при смерті мутантів (`CCat`).

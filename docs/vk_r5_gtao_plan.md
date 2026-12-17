# План додавання GTAO (Ground-Truth Ambient Occlusion) для Vulkan (`-r5`)

## Мета
Додати фізично коректну технологію **GTAO** (*Practical Real-Time Strategies for Accurate Indirect Occlusion*, Jimenez et al. / Activision) у Vulkan RHI (`xrRender_VK` / `-r5`) з edge-aware bilateral denoise, сумісністю з multi-bounce colored AO, інтеграцією в меню **Відео → Додаткові** та контрактними тестами.

## Архітектурні обмеження `xrRender_VK`
- `-r5` є forward-рендерером без G-Buffer нормалей: view-space нормаль відновлюється з `D32_SFLOAT` глибини через `inverse_projection` із 5-tap min-discontinuity захистом від ореолів на силуетах.
- Заборонено семплити `D32_SFLOAT` лінійним семплером — усі вибірки глибини виконуються через `nearest_clamp_sampler` (або `.Load()`).
- Для параметрів перевикористовується наявний `screen_effect_constants` (`128` байт у `material_contract.h`, слоти `viewport.zw`, `source_bounds.zw`, `filter_parameters.zw` вільні) — зміни ABI/SPIRV-Reflect не потрібні.
- Усі зміни в `anomaly-monolith-vk/gamedata/` мають бути синхронізовані в `Anomaly/gamedata/` для запуску з `-fsltx Anomaly\fsgame.ltx`.

---

## Фази реалізації

### Фаза 1 — Консольна команда та параметри RHI
- `src/Layers/xrRender/xrRender_console.cpp`:
  - Додати `{"gtao", 4}` у `qssao_mode_token`.
  - Додати `case 4:` у `CCC_SSAO_Mode::Execute` із безпечним fallback-станом прапорів для R4 (HBAO), зберігаючи значення `ps_r_ssao_mode = 4` для R5.
- `src/Layers/xrRender_VK/postprocess/vk_postprocess_stack.h`:
  - Додати `frame_index` та `ao_falloff` у `vk_sss_params`.
  - Оновити діапазон `ssao_mode` (`1=SSDO, 2=HDAO, 3=HBAO, 4=GTAO`).
  - Додати метод `render_ao_bilateral_blur(...)` та хендли шейдерів `m_gtao_ps`, `m_ao_blur_ps`.

### Фаза 2 — Шейдер GTAO (`k_gtao_ps_hlsl`)
- `src/Layers/xrRender_VK/postprocess/vk_postprocess_stack.cpp`:
  - Відновлення позиції у view space (LH, `+X` вправо, `+Y` вгору, `+Z` вперед, Vulkan top-down NDC) з `(uv, depth)` через `inverse_projection`.
  - 5-tap min-discontinuity реконструкція view-space нормалі (`dPdx`, `dPdy` за мінімальною різницею глибини) для уникнення темних ореолів на силуетах.
  - Interleaved Gradient Noise (IGN) із темпоральним обертанням за `frame_index % 64` при активному TAA (та статичним просторовим патерном без TAA, щоб уникнути мерехтіння).
  - Multi-slice пошук кутів горизонту (`h_pos`, `h_neg`) із дистанційним falloff (`ao_falloff`) та bias-фільтром проти самозатінення і від'єднаних передніх об'єктів.
  - Аналітичний косинусно-зважений інтеграл півсфери (Jimenez 2016) із контрольно-варіативною нормалізацією на похилих площинах.
  - Профілі якості: Low (`2×3`), Medium (`2×4`), High (`3×4` slices×steps).
  - У `render_ssao(...)`: вибір `m_gtao_ps` для `ssao_mode == 4` і `m_ssao_ps` для `1..3`.

### Фаза 3 — Edge-Aware Separable Bilateral Denoise (`k_ao_bilateral_ps_hlsl`)
- `src/Layers/xrRender_VK/postprocess/vk_postprocess_stack.cpp`:
  - 5-tap сепарабельний (H + V) bilateral-фільтр для half-res `m_ao_rt`, який використовує просторовий Гаус та лінійну глибину з `g_depth` (через `nearest_clamp_sampler`) для зупинки розмиття на межах геометрії.
  - Зберігає канал `alpha` (`wetness`) без змін.
- `src/Layers/xrRenderPC_R4/r5_vulkan_render.cpp`:
  - Додати проміжний піврозмірний таргет `m_ao_blur_rt` (`r8g8b8a8_unorm`) з очищенням у `destroy()`.
  - Підняти clamp `sss.ssao_mode` до `1..4`, передати `frame_index = use_taa ? Device.dwFrame : 0u`, налаштувати фізичну силу GTAO (`0.68f`).
  - Після `render_ssao` виконувати H+V `render_ao_bilateral_blur` для GTAO (або при увімкненому `r2_ssao_blur`).
  - Передавати згладжену маску в `render_sss_wetness_ssr`, де вже працює Activision multi-bounce colored AO (`compute_colored_ao`).

### Фаза 4 — UI налаштування та локалізація
- `gamedata/scripts/ui_options_modded_exes.script`:
  - Для `renderer_r5` додати `{"gtao", "GTAO"}` у `content` перемикача `ssao_mode` (живе перемикання без перезапуску).
- `gamedata/configs/text/eng/ui_mm_modded_exes.xml` та `gamedata/configs/text/ukr/ui_mm_modded_exes.xml` (`windows-1251` + CRLF):
  - Оновити опис `ui_mm_video_advanced_r5_ao_desc` зі згадкою GTAO.
- Синхронізувати змінені файли у `Anomaly/gamedata/`.

### Фаза 5 — Контрактні тести та перевірка збірок
- `tests/h2_vk_pip_sss_nvg_ppe_contract.cpp`:
  - Перевірка GTAO (`ssao_mode = 4`) на синтетичній глибині: відсутність ореолу біля відокремленого силуету (`r >= 250`) та виразне контактне затінення у заглибленні (`r < 225`) на обох відстанях (`2 м` та `8 м`).
  - Перевірка edge-aware bilateral denoise (H + V): збереження різкої межі без протікання затінення на сусідній фон та збереження контактного затінення.
- Збірка та тестування:
  - `cmake --build --preset linux-x64-pal-release` + `ctest --preset linux-x64-pal-release --output-on-failure`
  - `cmake --build --preset windows-x64-cross-release` (`bin/xrEngine.exe`)
  - Перевірка синтаксису Lua (`luac -p`) та XML (включно з `cp1251`).

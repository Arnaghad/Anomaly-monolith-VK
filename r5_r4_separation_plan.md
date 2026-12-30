# Відокремлення Vulkan R5 від Direct3D 11 R4

> **Історичний документ.** Цей план описує проміжний етап відокремлення R5 від R4. Чинна архітектура спільного C++ ABI (`xrRender_common`), вибору бекенда до створення об’єктів та відкладеного завантаження Vulkan 1.4 у комбінованому Windows `xrEngine.exe` описана в [docs/r4_r5_shared_abi_plan.md](docs/r4_r5_shared_abi_plan.md).

Код R5 і його CMake-цілі розташовані в `src/Layers/xrRender_R5/`. Linux і Windows компілюють ту саму автономну бібліотеку `xrRender_R5` з `XRAY_NATIVE_R5`. Окремий міст `xrRender_R5_bridge` і delay-load `vulkan-1.dll` прибрано.

**Критерій повного відокремлення.** На Windows `xrEngine_R5.exe` (Vulkan 1.4, без DX/NVTT/`imgui_dx11`) збирається окремо від чистого DX11 `xrEngine.exe` (R4, без Vulkan і delay-load). Вибір між `-r4` і `-r5` зберігається через окремі виконувані файли (`AnomalyDX11.exe` / `AnomalyVK.exe`) і лаунчер. Команди нижче виконуються з кореня `anomaly-monolith-vk/`.

## Що вже зроблено

- [x] Перенесено `r5_vulkan_render.cpp` і `.h` до [xrRender_R5](src/Layers/xrRender_R5/). Виправлено підключення в `EngineAPI.cpp` і Linux smoke-тесті.
- [x] [CMake R5](src/Layers/xrRender_R5/CMakeLists.txt) визначає єдину автономну ціль `xrRender_R5` для Linux та Windows. Міст `xrRender_R5_bridge`, `XRAY_ENABLE_R5_BRIDGE` і `USE_DX11` у R5 прибрано.
- [x] Обидві платформи читають властивості `B_BmmD` та `B_DEFAULT` з `shaders.xr` одним кодом. Залежності від `CBlender_BmmD` і `CBlender_deffer_flat` прибрано.
- [x] `h1_source_hygiene_contract` перевіряє розташування файлів і прямі включення з каталогу R4.

## Автономна конфігурація Windows

- [x] Пресет `windows-x64-cross-r5-release` вмикає `XRAY_BUILD_WINDOWS_R5_ONLY`. У цій конфігурації немає цілей R1–R4, `imgui_dx11` та NVTT.
- [x] Windows smoke-тест використовує справжні фабрики й пул моделей. Він перевіряє ранній `FactoryPtr<IUIShader>`, життєвий цикл OGF і перемикання `r5_render_thread`.
- [x] MinGW записує карту компонування автономного EXE в `bin/xrEngine.map`.
- [x] Нативний R5 використовує наявний математичний код рушія для обернення матриці на обох платформах. Це прибирає виклик `D3DXMatrixInverse` із Windows R5.

## Спільні джерела та розкладка класів

- [x] Список `src/Layers/xrRender/engine_visual_sources.cmake` визначає спільні джерела моделей, скелетів, частинок, HOM та консолі. Автономний R5 компілює їх у `xrRender_R5`, комбінована збірка компілює їх у `xrRender_R4`.
- [x] Декодер `shaders.xr` використовує спільний шлях. Smoke-тест перевіряє `B_BmmD` версій 2 та 3 і `B_DEFAULT` версій 0 та 1.
- [x] У R5-only фабрика за замовчуванням і фабрика, яку реєструє `xrRender_R5_Connect()`, збігаються. Консоль і параметри wallmarks мають по одному визначенню на EXE.
- [x] Спільний список `src/Layers/xrRender/engine_visual_sources.cmake` компілюється у `xrRender_R5` з `XRAY_NATIVE_R5` на обох платформах.
- [x] `xrEngine_R5.exe` (Vulkan) і `xrEngine.exe` (чистий DX11 R4) мають повну ізоляцію залежностей; delay-load обхід `xr_vulkan_delay` прибрано.
- [x] `stage_anomaly_dir.sh` за замовчуванням пакує `xrEngine_R5.exe` як `AnomalyVK.exe` та `xrEngine.exe` як `AnomalyDX11AVX.exe`/`AnomalyDX11.exe`; `--win-r5-exe <шлях>` дозволяє підставити інший файл.

## Перевірки перед злиттям

| Конфігурація | Критерій приймання |
| --- | --- |
| Linux R5 | Проходять smoke-тест і перевірка структури джерел. У залежностях відсутні R4, D3D та DXGI. |
| Windows лише R5 | Чиста збірка без цілі R4. Карта лінкування не містить `libxrRender_R4.a`. Працюють меню, завантаження рівня, повторне завантаження та вихід. |
| Windows R4 + R5 | Перевірено обидва ключі запуску та перемикання після перезапуску. На системі без Vulkan запускається R4. |
| Windows лише R4 | З `XRAY_BUILD_VULKAN_RHI=OFF` відсутні фабрики Vulkan, міст і залежність від завантажувача Vulkan. |
| Ігрова перевірка | На копії `player - autosave` у Мертвому місті перевірити перший кадр, NPC, HUD, частинки, землю, тіні та повторне завантаження з `r5_render_thread 0` і `1`. |

### Результати

- **Windows R5-only.** Кросзбірка та smoke-тест під Wine пройшли. У карті компонування відсутні `libxrRender_R4.a`, міст і `imgui_dx11`. У таблиці імпорту EXE є `vulkan-1.dll), а D3D, D3DX і DXGI відсутні.
- **Автозбереження.** Під Wine автономний EXE завантажив `player - autosave` і показав світ та HUD із `r5_render_thread 0` і `1`. Повторне завантаження та штатний вихід пройшли з `r5_render_thread 1`. Повторне завантаження з `r5_render_thread 0` окремо не проганялося.
- **Windows R4/R5.** Комбінований EXE зберігає відкладений імпорт `vulkan-1.dll`. Під Wine режим `-r4` дійшов до головного циклу із заблокованим для гри `vulkan-1.dll`. Wine використовував DXVK, тому цей прогін не замінює перевірку на фізичній Windows-системі без Vulkan. У режимі `-r5` пройшли завантаження збереження, повторне завантаження і штатний вихід.
- **R4-only.** Конфігурація CMake з `XRAY_BUILD_VULKAN_RHI=OFF` згенерувала граф `xrEngine` без Vulkan. Цю конфігурацію перевірено на рівні графа збірки.
- **Linux.** Нативний EXE та 32 тести пройшли. Окремий звуковий smoke-тест вимагає розпакованого `music/guitar_4.ogg`, якого немає за шляхом до тестових даних у поточному пресеті.

### Команди для поточної структури

```sh
cmake --preset linux-x64-release
cmake --build --preset linux-x64-release --target xrEngine h0_render_r5_linux_smoke renderer_selection_contract
ctest --preset linux-x64-release -R 'h0_render_r5_linux_smoke|h1_source_hygiene_contract|renderer_selection_contract|r1_r2_r3_cmake_contract' --output-on-failure

cmake --preset windows-x64-cross-r5-release
cmake --build --preset windows-x64-cross-r5-release --target xrEngine_R5 h0_render_r5_windows_smoke
x86_64-w64-mingw32-objdump -p build/windows-x64-cross-r5-release/bin/xrEngine_R5.exe

cmake --preset windows-x64-cross-release
cmake --build --preset windows-x64-cross-release --target xrEngine xrEngine_R5
x86_64-w64-mingw32-objdump -p build/windows-x64-cross-release/bin/xrEngine.exe | grep -iE 'DLL Name|Delay Import'
x86_64-w64-mingw32-objdump -p build/windows-x64-cross-release/bin/xrEngine_R5.exe | grep -iE 'DLL Name|Delay Import'

cmake --preset windows-x64-cross-release -B build/win-r4-only -DXRAY_BUILD_VULKAN_RHI=OFF
cmake --build build/win-r4-only --target xrEngine
```

Автономний `xrEngine_R5.exe` підставляється в пакет за замовчуванням або явно через `--win-r5-exe <шлях>`.

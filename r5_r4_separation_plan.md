# Відокремлення Vulkan R5 від Direct3D 11 R4

Код R5 і його CMake-цілі розташовані в `src/Layers/xrRender_R5/`. Linux та опційна конфігурація Windows R5 компілюють той самий набір вихідних файлів з `XRAY_NATIVE_R5`. У комбінованому `xrEngine.exe` міст використовує спільну з DX11 розкладку класів.

**Критерій повного відокремлення.** У Windows має збиратися і запускатися варіант `-r5` без збирання `xrRender_R4`. Сумісна збірка з обома рендерерами повинна зберегти вибір `-r4` і `-r5`, а режим R4 має працювати за відсутності Vulkan. Команди нижче виконуються з кореня `anomaly-monolith-vk/`.

## Що вже зроблено

- [x] Перенесено `r5_vulkan_render.cpp` і `.h` до [xrRender_R5](src/Layers/xrRender_R5/). Виправлено підключення в `EngineAPI.cpp` і Linux smoke-тесті.
- [x] [CMake R5](src/Layers/xrRender_R5/CMakeLists.txt) визначає `xrRender_R5` для Linux та `xrRender_R5_bridge` для Windows. Міст більше не лінкує `xrRender_R4` напряму й не використовує `XRRENDER_R4_EXPORTS` або заголовки каталогу R4.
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
- [ ] Повний поділ реалізацій моделей і частинок у комбінованому процесі потребує спільної розкладки даних для обох бекендів. Цей крок потрібен для прибирання `USE_DX11` з комбінованого моста. Поточна автономна конфігурація використовує власну розкладку в окремому EXE.

## Вибір рендерера та розгортання

- [x] Windows R5-only використовує гілку вибору `NativeR5` і реєструє лише `renderer_r5`. Прапорець `rsR4` і формат ресурсів `RENDER == R_R4` зберігають сумісність налаштувань і даних.
- [x] CMake прив'язує delay-load Vulkan до властивості `XRAY_DELAY_LOAD_VULKAN` комбінованої цілі `xrEngine`. Автономний EXE імпортує потрібний йому завантажувач Vulkan напряму.
- [x] `stage_anomaly_dir.sh --win-r5-exe <шлях>` підставляє окремий EXE як `AnomalyVK.exe`. DX11 та джерела решти EXE визначаються чинними параметрами скрипта. Тест пакування перевіряє обидва варіанти та запис у маніфесті.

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
cmake --build --preset windows-x64-cross-r5-release --target xrEngine h0_render_r5_windows_smoke
x86_64-w64-mingw32-objdump -p build/windows-x64-cross-r5-release/bin/xrEngine.exe

cmake --preset windows-x64-cross-release
cmake --build --preset windows-x64-cross-release --target xrRender_R5_bridge xrEngine
x86_64-w64-mingw32-gcc-nm -C -u build/windows-x64-cross-release/lib/libxrRender_R5_bridge.a
x86_64-w64-mingw32-objdump -p build/windows-x64-cross-release/bin/xrEngine.exe | grep -iE 'DLL Name|Delay Import'

cmake --preset windows-x64-cross-release -B build/win-r4-only -DXRAY_BUILD_VULKAN_RHI=OFF
cmake --build build/win-r4-only --target xrEngine
```

Автономний EXE можна підставити в пакет через `--win-r5-exe build/windows-x64-cross-r5-release/bin/xrEngine.exe`. Типовий Windows-пресет використовує комбінований R4/R5.

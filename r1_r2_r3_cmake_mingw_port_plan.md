# Anomaly Monolith-VK — план портування R1, R2 і R3 на CMake + MinGW-w64

**14 грудня 2026 · `h0-cmake-mingw` · Windows x64 · статус — порт зібрано вперше, триває приймання**

**Мета.** Зібрати `xrRenderPC_R1`, `xrRenderPC_R2` і `xrRenderPC_R3` з цього репозиторію разом із поточними `xrCore`, `xrEngine`, `xrGame`, `xrServerEntities` та LuaJIT. Усі п’ять режимів лаунчера мають працювати з однією інсталяцією Anomaly 1.5.3, однією `gamedata/` Monolith-VK і сумісними збереженнями. Для R1–R3 зберігаємо їхні Direct3D-бекенди.

**Рішення.** Збирати три окремі Windows EXE. Кожен отримує один статичний рендерер і спільну логіку гри. Чинний `xrEngine.exe` залишається парою R4 + R5. Вибір між EXE виконує лаунчер, зміна сімейства рендерера потребує перезапуску.

Усі шляхи й команди нижче відносні до `anomaly-monolith-vk/`. Каталог `../Anomaly/` використовується лише для читання. Назви нових цілей, пресетів і параметрів пакування нижче — пропозиції для реалізації.

## 1. Що має отримати гравець

| Вибір у лаунчері | Ціль CMake → файл у збірці | Файли в ігровому `bin/` | Фактичний API | Допустимі значення `renderer` |
|---|---|---|---|---|
| DX8 / R1 | `xrEngine_R1` → `xrEngine_R1.exe` | `AnomalyDX8.exe`, `AnomalyDX8AVX.exe` | D3D9, статичне освітлення | `renderer_r1` |
| DX9 / R2 | `xrEngine_R2` → `xrEngine_R2.exe` | `AnomalyDX9.exe`, `AnomalyDX9AVX.exe` | D3D9, deferred | `renderer_r2a`, `renderer_r2`, `renderer_r2.5` за підтримки GPU |
| DX10 / R3 | `xrEngine_R3` → `xrEngine_R3.exe` | `AnomalyDX10.exe`, `AnomalyDX10AVX.exe` | D3D10 / 10.1 | `renderer_r3` |
| DX11 / R4 | `xrEngine` → `xrEngine.exe` | `AnomalyDX11.exe`, `AnomalyDX11AVX.exe` | D3D11 | `renderer_r4` |
| Vulkan / R5 | `xrEngine` → `xrEngine.exe` | `AnomalyVK.exe` | Vulkan 1.4 | `renderer_r5` |

Назва DX8 для R1 зберігає сумісність із лаунчером Anomaly. У коді `xrRender/HW.cpp` завантажує `d3d9.dll` і викликає `Direct3DCreate9`. R2a, R2 та R2.5 — режими одного R2. Окремий порт D3D8 і додаткові EXE для R2.5 не потрібні.

## 2. Стан до початку портування

| Ділянка | Що вже є в робочому дереві | Наслідок для порту |
|---|---|---|
| `CMakeLists.txt`, `CMakePresets.json` | `XRAY_BUILD_LEGACY_R1_R3=OFF`. Значення `ON` викликає `FATAL_ERROR`. У R1–R3 є проєкти Visual Studio, власних `CMakeLists.txt` немає. | Потрібні окремі цілі та дозволена комбінація опцій для Windows. |
| `src/xrEngine/EngineAPI.cpp` | Є `DllMainXrRenderR1/R2/R3`, список режимів і перевірка, що визначено лише один `STATIC_RENDERER_R*`. Кожен рендерер має власні `RImplementation`, `HW` та фабрики. | Одночасне лінкування архівів R1–R4 спричинить конфлікти символів і типів. |
| `src/xrEngine/CMakeLists.txt`, `src/xrGame/CMakeLists.txt` | Для Windows зафіксовано `STATIC_RENDERER_R4`. `xrGame` публічно лінкує `xrEngine_lib`, а той — `xrRender_R4`. | Потрібно розірвати транзитивну залежність від R4. Заміни одного макросу на EXE недостатньо. |
| `src/xrEngine/x_ray.cpp`, `xr_ioc_cmd.cpp`, `GIFResource.cpp` | Вибір R4/R5 частково задано властивостями файлів CMake. R1/R2 мають окремий порядок каналів GIF. | Збирати залежні від рендерера файли окремо для кожного EXE. |
| `src/launcher/`, `tools/stage_anomaly_dir.sh` | Лаунчер уже знає п’ять режимів. Скрипт копіює шість оригінальних DX8–DX10 EXE і старі DLL зі списку `WIN_LEGACY_FILES` з `../Anomaly/bin/`. | Навіть після успішної компіляції лаунчер запускатиме старий код, доки не зміниться пакування. |

### Перевірений склад джерел

Підраховано унікальні `ClCompile Include` у `src/Layers/xrRenderPC_RN/xrRender_RN.vcxproj`. Усі перелічені файли існують. Два записи в кожному проєкті — `src/xrEngine/ai_script_lua_debug.cpp` і `ai_script_lua_extension.cpp`. Вони вже збираються в `xrEngine_lib`. Чинний CMake R4 виключає саме цю пару.

| Рендерер | Всього у VCXPROJ | Власні `xrRenderPC_RN` | Спільні `xrRender` | `xrRenderDX9` | `xrRenderDX10` | Початковий список CMake без двох файлів рушія |
|---|---:|---:|---:|---:|---:|---:|
| R1 | 136 | 20 | 113 | 1 | 0 | **134** |
| R2 | 187 | 59 | 125 | 1 | 0 | **185** |
| R3 | 217 | 65 | 121 | 0 | 29 | **215** |
| R4, контроль | 227 | 74 | 121 | 0 | 30 | **225** |

Ці числа фіксують стартову ревізію. У тесті порівнювати множини шляхів і документувати винятки. Перевірка лише кількості пропустить випадкову заміну файла.

**Перші відтворені помилки.** На Linux препроцесор `x86_64-w64-mingw32-g++` 16.2.1 з `-E` для `xrRender_RN.cpp` зупинився в R1 і R2 на `../xrRender/resourcemanager.h` замість `ResourceManager.h`, у R3 на `D3Dx10core.h` замість `sdk/include/dxsdk/D3DX10core.h`. Це перевірка точок входу. Повну компіляцію, лінкування і запуск ще треба виконати.

## 3. Порядок реалізації

| Етап | Зміст окремої зміни | Критерій переходу |
|---|---|---|
| P0 | Зафіксувати поведінку R4/R5, перелік хуків і тестову інсталяцію | Є еталонні логи, список Lua API та контрольне збереження |
| P1 | Розділити спільну й залежну від рендерера частини CMake | Старі пресети збираються, R4/R5 проходять контрольні запуски |
| P2 | Підняти R1 і спільний D3D9-код | R1 відображає меню, рівень, HUD і переживає скидання пристрою |
| P3 | Додати R2 та його три режими | Лог і зображення підтверджують кожен доступний режим |
| P4 | Підняти R3 і перевірити спільні з R4 файли | Працюють D3D10, перевірка 10.1, MSAA та повторне завантаження рівня |
| P5 | Підключити лаунчер, ранній вибір режиму і пакування | Усі шість імен DX8–DX10 ведуть до потрібних збірок Monolith-VK |
| P6 | Перевірити хуки, `gamedata/`, збереження і регресії | Закрито матрицю приймання в розділі 5 |

### P0. Еталон сумісності

- [ ] Підготувати окрему тестову інсталяцію з `db/`, `fsgame.ltx`, базовою `gamedata/` Anomaly і накладеними файлами репозиторію. Виділити власну `appdata/`, використовувати копії збережень. Не змінювати вихідну гру чи робочі інсталяції користувача.
- [ ] Зібрати поточний `windows-x64-cross-release` з вимкненим портом. Зберегти ідентифікатор ревізії, локальні відмінності, параметри збірки, версію компілятора, перелік завантажених DLL, логи R4/R5, скриншоти меню та однієї сцени на `l05_bar`.
- [ ] На R4 зняти перелік доступних Lua-функцій, класів, методів і callback-ів після ініціалізації скриптів та після завантаження рівня. Додати перелік обов’язкових точок входу з `gamedata/scripts/` і тести поведінки з розділу 5. Це дасть змогу помітити втрачений реєстратор навіть за успішного старту гри.

### P1. Сформувати граф цілей CMake

1. У кореневому `CMakeLists.txt` замінити безумовну заборону перевіркою платформи. Дозволити `XRAY_BUILD_LEGACY_R1_R3=ON` для повної Windows x64 MinGW-збірки, включно з кроскомпіляцією. Для нативного Linux і `XRAY_BUILD_PAL_TESTS_ONLY=ON` залишити зрозумілу діагностику несумісних опцій. Початкове значення — `OFF`.
2. У Windows-гілці залишити в `xrEngine_lib` спільні джерела. Винести `EngineAPI.cpp`, `xr_ioc_cmd.cpp`, `GIFResource.cpp` у варіантну частину. Збирати її безпосередньо в кожному EXE разом із `x_ray.cpp` та `resource.rc`. Перенести для цих файлів потрібні include-каталоги, `ENGINE_BUILD`, SDL3 і залежності. Генерацію `stalker_icon_ico.h` залишити одноразовою.
3. Прибрати Windows-прив’язку `xrEngine_lib PUBLIC xrRender_R4` і `STATIC_RENDERER_R4` зі спільних бібліотек. Зберегти одне складання `xrGame` з усіма джерелами `xrServerEntities`, `shader_bus_script.cpp` і `spawn_overlays.cpp`. Перевірити заголовки та інлайн-функції на залежність від макросів рендерера. Залежні одиниці компіляції також винести до відповідного варіанта.
4. Ввести функцію CMake для створення Windows EXE. Передавати їй ціль, статичний рендерер, його макрос і перелік бібліотек. Зберегти `LINK_GROUP:RESCAN` для циклічних статичних залежностей, спільні системні бібліотеки й копіювання runtime DLL. Кожен EXE має збиратися окремою командою без попередньої збірки `xrEngine`.
5. Замінити Windows-властивості `set_property(SOURCE ... XRAY_ENABLE_R5_BRIDGE)` на `target_compile_definitions(... PRIVATE ...)` відповідного EXE. Залишити назву цілі `xrEngine` для R4/R5. Від неї залежить вибір `xr_vulkan_delay` у `src/Layers/xrRender_VK/CMakeLists.txt`. Нативний Linux зберігає власні `XRAY_NATIVE_R5` і `xrRender_R5`.

| Ціль EXE | Приватний макрос EXE | Статична бібліотека | Приватні макроси бібліотеки |
|---|---|---|---|
| `xrEngine_R1` | `STATIC_RENDERER_R1` | `xrRender_R1` | `XRRENDER_R1_EXPORTS` |
| `xrEngine_R2` | `STATIC_RENDERER_R2` | `xrRender_R2` | `XRRENDER_R2_EXPORTS` |
| `xrEngine_R3` | `STATIC_RENDERER_R3` | `xrRender_R3` | `XRRENDER_R3_EXPORTS`, `USE_DX10` |
| `xrEngine` | `STATIC_RENDERER_R4`, за наявності моста `XRAY_ENABLE_R5_BRIDGE` | `xrRender_R4`, опційно `xrRender_R5_bridge` з фабриками | `XRRENDER_R4_EXPORTS`, `USE_DX11` для R4 |

**Списки і параметри компіляції**

- [ ] Додати `CMakeLists.txt` у три `src/Layers/xrRenderPC_RN/`. Використати явні списки джерел із VCXPROJ, без `GLOB_RECURSE` і без залежності збірки від Visual Studio. Спільні списки шляхів дозволено винести у `cmake/`. Кожна бібліотека компілює ці файли заново, бо її `stdafx.h` задає власні `RENDER`, типи і розкладку `CRender` та `CHW`.
- [ ] Першим у приватних include-шляхах поставити каталог відповідного `xrRenderPC_RN`. Далі додати `xrRender`, потрібний `xrRenderDX9` чи `xrRenderDX10`, спільні заголовки рушія й SDK. Зберегти `SYSTEM AFTER PRIVATE` для `sdk/include/dxsdk`, як у R4. Перевірити фактично вибрані заголовки через `-H`.
- [ ] Виправити регістр і роздільники у директивах `#include`, зокрема `stdafx.h`, `IGame_Level.h`, `IGame_Persistent.h`, `FBasicVisual.h`, `blenders/Blender.h`, `blenders/Blender_CLSID.h`, `d3dcompiler.h`. Зберегти зворотні скісні риски у внутрішніх ключах VFS.
- [ ] Явно задати `cxx_std_23` для нових цілей, оскільки `cmake/MonolithToolchain.cmake` задає базовий стандарт 17. Зберегти `XRAY_STATIC_BUILD`, узгоджені прапорці ABI, LTO у Release та наявний захист вирівнювання стеку MinGW x64. Перевіряти дійсні команди у `compile_commands.json` і карту лінкування.
- [ ] Зберегти спільні `xrAPI`, `xrCDB`, `xrParticles`, `xrPhysics`, `xrSound`, `xrNetServer`, `luajit`, `luabind`, `lua_extensions`, `imgui`, кодеки й потрібні бібліотеки R4. Перевірити публічні залежності `imgui` та `ReShadeCompat` від D3D11/DXGI. За потреби розділити їхні залежності за бекендом, зберігши функції, які викликають рушій і гра.

**Перевірка P1.** Для кожного Windows EXE знайти рівно один `STATIC_RENDERER_RN` на залежних файлах. Повторювати цю перевірку на P2–P4 у міру додавання цілей. У графі й карті лінкування R1–R3 мають бути відсутні R4, R5, `xrRender_VK_rhi` та Vulkan loader. Підтвердити запуск R4 без установленого Vulkan і запуск R5 на системі з Vulkan.

**Як запускати P2–P4 до інтеграції лаунчера.** Збирати окрему ціль командою на кшталт `cmake --build --preset windows-x64-cross-legacy-release --target xrEngine_R1`. Копіювати відповідний `xrEngine_RN.exe` та його DLL у тестовий `bin/`. Задати в тестовому `appdata/user.ltx` один рядок із потрібним токеном, наприклад `renderer renderer_r1`, прибрати прапорці вибору рендерера з тестового `commandline.txt` і запускати EXE безпосередньо з робочим каталогом у корені тестової гри.

### P2. R1 і спільний шлях Direct3D 9

Почати з R1, бо всі 113 його файлів із `xrRender/` також входять до R2. Спершу зібрати бібліотеку, потім виконуваний файл і відразу завантажити рівень з тестової інсталяції.

- [ ] Включити `xrRenderPC_R1/FStaticRender*.cpp`, блендери, освітлення, `xrRender_R1.cpp`, а також D3D9-реалізації `xrRender/HW.cpp`, `ResourceManager_Resources.cpp`, `ResourceManager_Scripting.cpp`, `SH_RT.cpp`, `SH_Texture.cpp`, `Texture.cpp` і `xrRenderDX9/dx9r_constants_cache.cpp`. Для R1/R2 гілку D3D9 вибирає відсутність `USE_DX10` і `USE_DX11`.
- [ ] Звірити реалізації `IRender_interface`, `IRenderDeviceRender`, фабрик, UI, `iParticleCustom` і консольних команд з поточними заголовками. Зберегти реєстрацію `Render`, `RenderFactory`, `DU`, `UIRender`, `DRender` та `xrRender_initconsole()` у `DllMainXrRenderR1`. Кожен відсутній метод звірити з його викликами з гри.
- [ ] Лінкувати через CMake, починаючи з `d3d9`, `d3dx9_43`, `dxguid`. Уточнити список за невирішеними символами й PE-імпортами. Врахувати динамічне завантаження `d3d9.dll` і прапорець `D3DXSHADER_USE_LEGACY_D3DX9_31_DLL` у `FStaticRender.cpp`. Перевірити фактично потрібні D3DX DLL на холодному кеші. Чинний `HWCaps.cpp` уже обмежує NVAPI умовою `_MSC_VER`.
- [ ] Простежити ланцюжок SDL3 → `native_surface_handle` → `as_win32_hwnd_raw()` → `CHW::CreateDevice/Reset`. Перевірити втрату пристрою, звільнення та відновлення ресурсів, `ImGui_ImplDX9`, кольори GIF й відтворення відео.
- [ ] Перевірити `shaders/r1/ui_icons.{s,vs,ps}`, статичне освітлення, геометрію рівня, моделі, рослинність, частинки, HUD, інвентар і скриншот. Зберегти лог повторного старту з `appdata/shaders_cache/r1/`.

### P3. R2, R2a і R2.5

- [ ] Додати `xrRenderPC_R2/r2.cpp`, `r2_loader.cpp`, `r2_R_render.cpp`, `r2_rendertarget*.cpp`, локальні блендери та решту списку R2. Порівняно з R1 у `xrRender/` є ще 12 файлів, серед них `uber_deffer.cpp`, `r__occlusion.cpp`, `r__pixel_calculator.cpp` і дев’ять фаз постобробки.
- [ ] Зберегти `D3DXCompileShader`, вибір профілю, розбір таблиці констант CTAB і CRC джерел. Перевірити варіанти `gamedata/shaders/r2/`, зокрема `ui_icons` та `combine_2_naa.ps`. Перемикання R2a → R2 → R2.5 з повторним запуском не повинно повторно використати несумісний байткод із `shaders_cache/r2/`.
- [ ] Розрізнити базову перевірку `r2_test_hw.cpp` і `SupportsAdvancedRendering()` у `xrRender_R2.cpp`. Нині `CreateRendererList()` виставляє базову підтримку R2 без виклику першої перевірки. Обробити невдалий `GetDeviceCaps`, а також відсутність потрібних MRT або профілю шейдера. Показувати R2.5 лише після успішної перевірки розширеного режиму.
- [ ] Перевірити режими за таблицею нижче відразу після вибору та після повного читання `user.ltx`. Для кожного зафіксувати ефективні `o.sunstatic` й `o.advancedpp` у `r2.cpp`, результат освітлення, тіні та постобробку.

| Токен | Активний прапорець серед `rsR2/rsR3/rsR4` | `r2_sun_static` | `r2_advanced_pp` | `g_current_renderer` |
|---|---|---:|---:|---:|
| `renderer_r1` | жоден | 1 | 0 | 1 |
| `renderer_r2a` | `rsR2` | 1 | 0 | 2 |
| `renderer_r2` | `rsR2` | 0 | 0 | 2 |
| `renderer_r2.5` | `rsR2` | 0 | 1 | 2 |
| `renderer_r3` | `rsR3` | 0 | 1 | 3 |

### P4. R3 і Direct3D 10/10.1

- [ ] За основу взяти список R3. Його 121 файл із `xrRender/` збігається з R4. У `xrRenderDX10/` він використовує 29 із 30 файлів R4, без `dx10EventWrapper.cpp`. Включити `xrRender/Debug/dxPixEventWrapper.cpp` та власні `r3.cpp`, `r3_loader.cpp`, `r3_R_render.cpp`, `r3_rendertarget*.cpp` і блендери R3. Перевірити також Debug, де PIX може викликати `D3DPERF_*`.
- [ ] Перевірити `xrRenderDX10/DXCommonTypes.h`, `xrRender/HW.h`, `dx10HW.cpp`, COM-інтерфейси й GUID під MinGW. Початкові залежності — `d3d10`, `d3dx10_43`, `dxgi`, `dxguid`, `d3dcompiler`. Уточнити потребу в `d3d10_1`, `d3dx9_43` і `d3d9` за реальними викликами.
- [ ] У `r2_test_hw.cpp` каталогу R3 перевірити валідність адаптера до `CheckInterfaceSupport`. Зіставити результат `SupportsDX10Rendering()` з реальним створенням пристрою. У `dx10HW.cpp` рівень 10.1 зараз виставляється без перевірки результату `D3DX10GetFeatureLevel1`. Вимагати успіх і валідний `pDevice1`, інакше залишати 10.0. Перевірити життєвий цикл COM-посилань при повторному створенні пристрою.
- [ ] Зберегти шляхи `D3DCompile`, `D3DReflect`, `ImGui_ImplDX10` і окремий кеш `shaders_cache/r3/`. R3 та R4 обидва читають вихідні шейдери з `shaders/r3/`, тому кожну зміну спільного HLSL перевіряти також на R4 з його кешем `r4/`.
- [ ] Перевірити MSAA вимкнено і з підтримуваним числом семплів, дощ, тіні, рослинність, HUD, відео, зміни роздільності, монітора й повноекранного режиму. Відсутність DX10 має давати зрозумілу помилку без падіння або прихованого запуску іншого EXE.

### P5. Вибір режиму, лаунчер і пакування

**Вибір рендерера**

1. У `EngineAPI.cpp` відокремити перевірку можливостей від ініціалізації. Зараз для R2 і R3 як `CreateRendererList()`, так і `InitializeNotDedicated()` здійснюють `DLL_PROCESS_ATTACH`. Забезпечити одну реєстрацію фабрик і команд до `Device.ConnectToRender()`, одну парну деініціалізацію. Зберегти наявну послідовність R4/R5 під окремим регресійним тестом.
2. У `x_ray.cpp` обмежити вибір режимами конкретного EXE. R1 і R3 завжди мають власний токен. Для R2 запропоновано точні аргументи `-r2a`, `-r2`, `-r2.5`. Порівнювати цілі аргументи, бо `strstr(..., "-r2")` також збігається з двома іншими. Підтримати `-r1` і `-r3` для прямого запуску.
3. Пріоритет для R2 — сумісний явний аргумент процесу → сумісний аргумент із `commandline.txt` → допустимий токен з `user.ltx` → типовий R2.5, далі R2 або R2a за можливостями. `xrCore.cpp` додає вміст файла до `Core.Params`, тож зберегти джерело аргументів до об’єднання. Застарілий `-r5` чи чужий токен пропускати із записом причини в лог.
4. Перевірити повторне читання конфігурації в `Startup() → execUserScript()`, а також `CCC_r2::Execute/Status/Save` у `xr_ioc_cmd.cpp`. Не дозволяти другому читанню змінити вже обраний режим. Для разового CLI-перевизначення зберігати попередній вибір користувача. Визначати назву за `vid_quality_token`, без фіксованих числових індексів.
5. У `src/launcher/launcher_config.cpp` та `anomaly_launcher_win.cpp` узгодити `target_engine_exe_name()`, `build_commandline()`, запис `user.ltx` і фактичний виклик `CreateProcessW`. Зберегти формат `AnomalyLauncher.cfg`, переслані аргументи, прив’язки клавіш та підтримуваний вибір R2a/R2. Нині DX9 записує R2.5 безумовно. При першому виборі DX9 залишити R2.5 типовим за наявності підтримки.

**Джерела бінарників**

- [ ] Додати до `tools/stage_anomaly_dir.sh` явний режим `--legacy-source monolith`, каталоги `--win-bin-dir` і `--legacy-baseline-bin-dir`. У цьому режимі взяти всі DX8–DX10 EXE зі збірок у таблиці розділу 1. Перевіряти повний комплект до зміни цільової папки, включно з `--sync-only`. Відсутній EXE має зупинити пакування з назвою відсутнього файла.
- [ ] Звичайні `AnomalyDX8/9/10.exe` брати зі збірки з `XRAY_ENABLE_X86_64_V3=OFF`, варіанти `*AVX.exe` — з окремої збірки з `ON`. Перезбирати і залежності в різних каталогах. Перевірити вимоги всього процесу до CPU. Для v3 потрібен повний набір можливостей x86-64-v3, одного AVX недостатньо. Відобразити це в лаунчері та вибирати базовий файл на несумісному CPU.
- [ ] Перевірити звичайні, відкладені та динамічні імпорти. Старі `icudt65.dll`, `icuuc65.dll`, `tbb.dll`, `soft_oal.dll` залишити лише для явного старого режиму пакування, якщо він потрібний. Для Monolith-VK брати актуальні DLL з MinGW-збірки, перевірити передумови DirectX runtime. Повний пакет R4/R5 зберігає `dxcompiler.dll`. Задокументувати її джерело, оскільки поточний список `_XRENGINE_RUNTIME_DLLS` її не додає.
- [ ] Для кожного EXE записати у звіт пакування SHA-256, вихідну ціль CMake, профіль CPU та ревізію. У лог запуску додати назву статичного рендерера, обраний токен і фактичний API. Звірити хеші **після** копіювання, щоб виявляти старі файли, зокрема після оновлення наявної інсталяції.
- [ ] Після P6 зробити `monolith` типовим для повного Windows-пакета, оновити `README.md` та `docs/anomaly_launcher_plan.md`. Попередню схему, якщо її зберігаємо, дозволяти лише явно через `--legacy-source vanilla` для діагностики в окремому каталозі.

## 4. Збірка й перевірка пакета

На P1 додати до `CMakePresets.json` дві пари пресетів configure/build. В обох конфігураціях успадкувати `windows-x64-cross-release`, явно перевизначити `binaryDir` на `${sourceDir}/build/${presetName}` і ввімкнути `XRAY_BUILD_LEGACY_R1_R3=ON`. Зберегти Ninja, SDL3 і `XRAY_USE_MIMALLOC=OFF`.

| Запропонований пресет | `XRAY_ENABLE_X86_64_V3` | `XRAY_BUILD_VULKAN_RHI` | Що збирати |
|---|---|---|---|
| `windows-x64-cross-legacy-release` | ON | ON | R1–R3 для `*AVX.exe`, чинний R4/R5, лаунчер |
| `windows-x64-cross-legacy-baseline` | OFF | OFF | R1–R3 для звичайних EXE, перевірка незалежності від Vulkan |

**Збірка пакета.** Перед пакуванням перевірити наявність Windows DXC для R5. Змінна `stage` має вказувати на окремий тестовий каталог.

```bash
set -eu
full=windows-x64-cross-legacy-release
base=windows-x64-cross-legacy-baseline
stage="../Anomaly-Monolith-VK-R123-test"

cmake --preset "$full"
cmake --build --preset "$full" --target xrEngine_R1 xrEngine_R2 xrEngine_R3 xrEngine AnomalyLauncher
cmake --preset "$base"
cmake --build --preset "$base" --target xrEngine_R1 xrEngine_R2 xrEngine_R3 xrEngine

for preset in "$full" "$base"; do
    for r in 1 2 3; do
        exe="build/$preset/bin/xrEngine_R$r.exe"
        sha256sum "$exe"
        x86_64-w64-mingw32-objdump -p "$exe" | grep 'DLL Name'
    done
done

bash tools/stage_anomaly_dir.sh --platform windows --target "$stage" \
    --repo "$PWD" --source-anomaly "$PWD/../Anomaly" --no-saves \
    --legacy-source monolith --win-bin-dir "$PWD/build/$full/bin" \
    --legacy-baseline-bin-dir "$PWD/build/$base/bin"

for r in 1 2 3; do
    dx=$((r + 7))
    cmp "build/$base/bin/xrEngine_R$r.exe" "$stage/bin/AnomalyDX$dx.exe"
    cmp "build/$full/bin/xrEngine_R$r.exe" "$stage/bin/AnomalyDX${dx}AVX.exe"
done
```

Для перевірки сумісності збережень після `--no-saves` покласти в тестову `appdata/savedgames/` тільки контрольні копії. Перелік з `objdump` доповнити логом завантаження DLL у Windows або Wine, бо `LoadLibrary` не відображається в таблиці статичних імпортів.

Для перевірки під Wine/DXVK використовувати оригінальний x64 DirectX runtime в окремому префіксі. З холодним кешем Wine-компілятор відхилив глобальні `half` у залежностях R1 `ui_icons.vs`. Той самий EXE з `d3dx9_43.dll` і `d3dx9_31.dll` із DirectX June 2010 успішно завантажив `l05_bar`. Для R3 підготувати також `d3dx10_43.dll` та потрібну версію `d3dcompiler`.

**Нативний MinGW на Windows.** Повторити конфігурацію з `cmake --preset windows-x64-release -DXRAY_BUILD_LEGACY_R1_R3=ON`, збірку `cmake --build --preset windows-x64-release` та `ctest --preset windows-x64-release --output-on-failure`. Так само перевірити `windows-x64-debug`. Після перевірки повернути профілі до штатних значень повторною конфігурацією пресетів. Кросзбірка Windows EXE на Linux сама по собі не виконує Windows-тести.

## 5. P6. Приймання сумісності з Monolith-VK

### Обов’язкові C++-хуки та наочні перевірки

Критерій повноти — усі спільні C++-хуки й доступний із Lua API тієї самої ревізії. Порівняти з еталоном P0 назви, сигнатури та спостережувану поведінку. Кожну відмінність прив’язати до конкретного місця в коді та тесту. Відсутня спільна функція, заглушка замість обробника або необхідність вимикати скрипт з нашої `gamedata/` блокують приймання.

| Контракт | Де перевіряти | Очікуваний результат у кожному EXE |
|---|---|---|
| Реєстрація Lua та версія | `src/xrServerEntities/script_engine_export.cpp`, `script_ini_file_script.cpp`, `scripts/_g_patches.script` | Реєстратори присутні після LTO. Виклики `get_modded_exes_name()` і `get_modded_exes_version()` працюють, `MODDED_EXES_VERSION` узгоджено з C++. |
| VFS, LuaJIT та unlocalizers | `script_storage.cpp`, `configs/unlocalizers/unlocalizer_ui_options.ltx`, `scripts/ui_options_modded_exes.script` | Файли репозиторію мають пріоритет над базовими. Доступний `ui_options.opt_temp`, меню Modded Exes відкривається і зберігає налаштування. |
| DXML і callback-и | `axr_main.script`, `dxml_core.script`, `modxml_test.script`, `docs/DXML.md` | Зареєстрований `on_xml_read` змінює `ui_st_game_version` у тесті англійською й українською. При повторному завантаженні немає дублювання обробників. |
| DLTX та зміни світу | `configs/mod_*.ltx`, `configs/spawn_overlays.ltx`, `src/xrGame/spawn_overlays.cpp` | Обрана контрольна правка збігається з R4 у новій грі й після завантаження. Звірити журнал із `docs/spawn_overlays.md`. |
| Shader Bus | `src/xrEngine/shader_bus.cpp`, `src/xrGame/shader_bus_script.cpp`, `xrRender/Blender_Recorder_StandartBinding.cpp`, `docs/shader_bus.md` | `shader_bus.version()` повертає поточну версію 7. Тестова зміна `float4` через Lua впливає на видимий результат шейдера, працюють читання, повторний запис і відновлення. |
| UI, ImGui та відображення | `dxImGuiRender.cpp`, `dxUIRender.cpp`, `imgui_shader_bus.script`, `ui_icons` для відповідного API | Текст, іконки, альфа-канал, GIF і діагностична панель коректні до й після скидання пристрою. Опції відповідають фактичному токену. |
| Збереження та міграція | `lua_extensions`, `scop_save_migrator.cpp`, `modded_exes_migration.script` | Контрольне збереження відкривається. Нове збереження повторно завантажується в тому самому EXE та в іншому режимі без втрати стану скриптів. |

**Межі графічного паритету.** За `docs/shader_bus.md` D3D9 підтримує прив’язку скалярів і векторів float. Для R3 додатково перевірити масиви, матриці й uint, які підтримує D3D10. На всіх трьох шляхах лишити `SHADER_BUS` у макросах компілятора й версію шини в ключі кешу. Діагностичний шейдер ставити тільки в тестову копію, фінальний прогін повторити з незміненою `gamedata/`. Функції суто R4/R5, зокрема HDR10 чи параметри Vulkan, мають коректні умови видимості в меню.

### Автоматизовані перевірки

- [ ] Розширити `tests/launcher_config_contract.cpp` на всі режими, обидва профілі CPU, сумісні R2-токени, відсутній EXE, застарілий `-r5`, повторне збереження конфігурації та збереження прив’язок. Перевірити скидання ключів `r1_*`, адже `is_gfx_reset_key()` зараз починається з `r2_*`. Застосувати перевірки, які дають ненульовий код за помилки й у Release, бо `NDEBUG` вимикає звичайний `assert`.
- [ ] Додати тести в `tests/` для порівняння списків джерел, перевірки прапорців і складу лінкування, вибору токена з обмеженим набором можливостей GPU, а також пакування з тестовими файлами. Негативний випадок — є всі оригінальні EXE, але бракує одного нового. Режим `monolith` має завершитися помилкою до зміни цільового каталогу.
- [ ] Звірити всі шість упакованих EXE з вихідними файлами збірки, по три на профіль CPU. Зберегти журнали старту та різницю переліків хуків. Контрактні тести з аналізом файлів запускати на хості, графічні — на цільовій системі.

Тест `h4_luajit_gc64_save_migration_contract` використовує наявний автосейв для перевірки відповідної версії. Для обов’язкової перевірки міграції справжнього v6 задати `XRAY_LEGACY_SAVE_FIXTURE_DIR` як каталог із парою `player - autosave.scop` та `player - autosave.scoc` і запустити CTest із фільтром `-R h4_luajit_gc64_save_migration_contract`. У цьому режимі відсутня пара або вже мігрований автосейв дають помилку.

### Матриця запусків

| Сценарій | Критерій успіху |
|---|---|
| Windows x64 та окремо Proton/DXVK для R1, R2a, R2, R2.5, R3 | Прямий запуск і запуск через лаунчер з кореня тестової гри. Обраний EXE, токен, API та прапорці збігаються. Непідтримуваний режим має перевірений шлях відмови або задокументований перехід усередині R2. |
| Порожній кеш → повторний старт | Меню, нова гра, завантаження `l05_bar`, кілька хвилин гри, HUD, PDA, інвентар, погода, вихід до меню, повторне завантаження та штатне завершення. Немає нових помилок Lua, XML, компіляції шейдерів чи відсутніх ресурсів. |
| Alt+Tab, зміна роздільності, режиму вікна й монітора | Відновлюються кадр, введення SDL3, UI, ImGui і відео. Відсутні чорний екран, зависання та повторна реєстрація команд. |
| R4 → R1 → R2 → R3 → R5 → R4 | Одна `gamedata/`, та сама тестова `appdata/`, передавання копії збереження між режимами. Налаштування й кеші інших режимів не ламають наступний запуск. |
| Збірки з `XRAY_BUILD_LEGACY_R1_R3=OFF` | Чинні Windows R4/R5, нативний Linux R5 та Linux PAL зберігають працездатність і склад залежностей. |

На Linux окремо перевірити стандартну кросзбірку Windows і обидва нативні профілі з вимкненим портом.

```bash
set -eu
cmake --preset windows-x64-cross-release
cmake --build --preset windows-x64-cross-release
for preset in linux-x64-pal-release linux-x64-release; do
    cmake --preset "$preset"
    cmake --build --preset "$preset"
    ctest --preset "$preset" --output-on-failure
done
```

**Умова випуску.** До звіту додати ревізію, профілі CPU, хеші EXE, звірку API, результати тестів, логи і скриншоти для кожного режиму. Відсутність обладнання для окремого сценарію позначати як «не перевірено». Порт готовий, коли всі спільні хуки працюють, кожен DX8–DX10 EXE походить з Monolith-VK, штатна `gamedata/` завантажується без спеціальних правок для запуску, а перевірки R4/R5 пройдено.

**Відкат.** Тримати зміни P1–P5 окремими комітами. Для повернення до чинного складу рушія вимкнути `XRAY_BUILD_LEGACY_R1_R3` і повторно зібрати звичайний пресет. Для відкату пакета відновити попередній перевірений комплект бінарників разом із відповідними даними в окремій інсталяції. Зберегти користувацьку `appdata/` і вихідну `../Anomaly/` недоторканими.

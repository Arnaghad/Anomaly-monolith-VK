# План відтворення нативного `AnomalyLauncher.exe`, `AnomalyVK.exe` (Windows) та прямого бінарного запускача `AnomalyVK` (Linux)

> **Статус:** Реалізовано та верифіковано (автоматизована збірка, unit-тест `launcher_config_contract`, аудит бінарників і ре-стейджинг обох папок; живе GUI-вікно під Proton/Windows не запускалось із headless-сесії).  
> **Базові директорії:**
> - Репозиторій: `/home/hturuta/Stalker/anomaly-monolith-vk`
> - Оригінальний еталон: `/home/hturuta/Stalker/Anomaly`
> - Windows-папка: `/home/hturuta/Stalker/Anomaly-Monolith-VK-Windows`
> - Linux-папка: `/home/hturuta/Stalker/Anomaly-Monolith-VK-Linux`

---

## 1. Мета та цільова структура директорій

Мета — привести обидві розгорнуті папки до максимально автентичного вигляду оригінальної Anomaly 1.5.3:
- **Windows:** прибрати `.bat`-заглушку, відтворити нативний GUI-лаунчер `AnomalyLauncher.exe` у корені папки та додати `AnomalyVK.exe` поруч із `AnomalyDX11.exe` у `bin/`.
- **Linux:** прибрати `.sh`-скрипт, розмістивши у корені папки прямий ELF-бінарник запуску **`AnomalyVK`**, зберігаючи стандартну розкладку `bin/xrEngine` + `bin/libdxcompiler.so`.

### 1.1. Цільова структура Windows (`/home/hturuta/Stalker/Anomaly-Monolith-VK-Windows/`)

```text
Anomaly-Monolith-VK-Windows/
├── AnomalyLauncher.exe          # Нативний 64-бітний Win32 GUI-лаунчер (без run_anomaly_vk.bat)
├── AnomalyLauncher.cfg          # Конфіг лаунчера (9 рядків, сумісний із оригіналом)
├── commandline.txt              # CLI-прапорці, які генерує лаунчер (напр. -r5 -smap4096)
├── fsgame.ltx
├── default-44100.mhr
├── default-48000.mhr
├── bin/
│   ├── AnomalyVK.exe            # Клон/reflink рушія (за замовчуванням -r5 / Vulkan 1.4)
│   ├── AnomalyDX11.exe          # Клон/reflink того ж рушія (за замовчуванням -r4 / DX11, сумісність з MO2)
│   ├── alsoft.ini
│   ├── dxcompiler.dll
│   ├── SDL3.dll
│   ├── discord_game_sdk.dll
│   ├── icuuc78.dll
│   ├── icudata78.dll
│   ├── libgcc_s_seh-1.dll
│   ├── libstdc++-6.dll
│   ├── libwinpthread-1.dll
│   ├── libjpeg-62.dll
│   ├── libogg-0.dll
│   ├── libvorbis-0.dll
│   └── libvorbisfile-3.dll
├── db/
├── gamedata/
├── appdata/
└── tools/
```

> **Оновлення (порт R1–R3 на CMake + MinGW-w64):** У режимі `tools/stage_anomaly_dir.sh --platform windows --legacy-source monolith` (типовий для повного пакування) `AnomalyDX8/9/10.exe` (baseline без `x86-64-v3`) та `AnomalyDX8/9/10AVX.exe` (`x86-64-v3`) беруться зі збірок Monolith-VK (`windows-x64-cross-legacy-baseline` і `windows-x64-cross-legacy-release`), без копіювання старих `icudt65.dll`, `icuuc65.dll`, `tbb.dll` та `soft_oal.dll`. `dxcompiler.dll` резолвиться з `--win-bin-dir` (або резервно з `build/windows-x64-cross-release/bin/` чи `--source-anomaly/bin/`), а кожен EXE проходить пост-перевірку SHA-256 із записом у `bin/staging_manifest.txt`. Режим `--legacy-source vanilla` збережено лише для явної діагностики.

### 1.2. Цільова структура Linux (`/home/hturuta/Stalker/Anomaly-Monolith-VK-Linux/`)

```text
Anomaly-Monolith-VK-Linux/
├── AnomalyVK                    # Прямий нативний ELF-запускач у корені (без run_anomaly_vk.sh)
├── commandline.txt              # -r5 -smap4096
├── fsgame.ltx
├── default-44100.mhr
├── default-48000.mhr
├── bin/
│   ├── xrEngine                 # Нативний Linux x64 рушій (-r5)
│   └── libdxcompiler.so
├── db/
├── gamedata/
├── appdata/
└── tools/
```

---

## 2. Архітектурні рішення

### 2.1. Чому Windows `AnomalyLauncher.exe` — нативний C++23 + Win32 API (не .NET/Mono)
Оригінальний `Anomaly/AnomalyLauncher.exe` є 32-бітною .NET/WinForms-збіркою. Для Monolith-VK доцільніше реалізувати лаунчер на **C++23 + Win32 API (Common Controls v6 + GDI+)**:
1. **Нульові зовнішні залежності:** компілюється наявним MinGW-w64 крос-тулчейном (`windows-x64-cross-release`) зі статичною лінковкою runtime (`-static -static-libgcc -static-libstdc++ -mwindows`). Не потребує .NET Framework, `wine-mono` чи додаткових DLL у корені папки.
2. **Миттєвий старт і стабільність під Proton/Wine:** нативний GDI+/Win32 не залежить від рендерингу WinForms у Mono, коректно масштабується (DPI manifest) і працює однаково на Windows 10/11 та під Proton.
3. **Єдиний бізнес-шар на C++:** парсинг `AnomalyLauncher.cfg`, генерацію `commandline.txt`, оновлення `appdata/user.ltx` і перевірку `checksums.md5` можна винести в чисту C++ бібліотеку та протестувати через CTest на Linux.

### 2.2. Як `bin/AnomalyVK.exe` і `bin/AnomalyDX11.exe` працюють з одного бінарника
У збірці `windows-x64-cross-release` (`XRAY_ENABLE_R5_BRIDGE`) обидва бекенди (`xrRender_R4` для DX11 і `xrRender_R5_bridge` + `xrRender_VK` для Vulkan 1.4) уже скомпільовані в одному `xrEngine.exe`:
- При розгортанні `stage_anomaly_dir.sh` створює у `bin/` два ідентичні файли через `cp -a --reflink=auto`: `bin/AnomalyVK.exe` та `bin/AnomalyDX11.exe` (на btrfs — **0 додаткових мегабайт**; у дистрибутиві Windows також дає просту ідентифікацію для користувача та Mod Organizer 2).
- У `src/xrEngine/x_ray.cpp` додається автодетект рендерера за іменем виконуваного модуля, якщо користувач запускає `.exe` напряму без прапорців `-r*`:
  - `AnomalyVK.exe` → за замовчуванням `renderer renderer_r5`;
  - `AnomalyDX11.exe` → за замовчуванням `renderer renderer_r4`;
  - явні CLI-прапорці (`-r5`, `-r4`) завжди мають найвищий пріоритет.

### 2.3. Чому Linux `AnomalyVK` — тонкий ELF-запускач у корені
У Linux користувач хоче запускати гру одним двійковим файлом із кореня папки без `.sh`-скрипта:
- `AnomalyVK` (~25–30 КБ C++23 ELF без зовнішніх залежностей, окрім стандартної `libc`/`libstdc++`) читає власний шлях через `/proc/self/exe`, переходить у корінь папки (`chdir`) і передає керування у `bin/xrEngine` через `execv()`.
- `execv()` заміщує процес напряму (0 зайвих процесів у дереві, коректна робота з будь-якої робочої директорії, збереження сигналів, кодів повернення та передача довільних аргументів командного рядка).
- `bin/xrEngine` і `bin/libdxcompiler.so` залишаються в `bin/`, тож `RUNPATH=$ORIGIN` для `libdxcompiler.so` і шлях пошуку `../fsgame.ltx` у `LocatorAPI.cpp` продовжують працювати без змін.

---

## 3. Детальний план реалізації за етапами

### Етап 1. Автодетект рендерера за ім'ям `.exe`
**Файли:**
- `src/xrEngine/x_ray.cpp` (біля рядків `1197–1219`, гілка `XRAY_ENABLE_R5_BRIDGE`)

**Задачі:**
1. Перед перевіркою `user.ltx` у гілці `#elif defined(XRAY_ENABLE_R5_BRIDGE)` визначити базове ім'я запущеного процесу (через `GetModuleFileNameA` на Windows або `Core.ApplicationPath` / `argv[0]`, у нижньому регістрі).
2. Застосувати пріоритет вибору рендерера:
   1. Якщо в `Core.Params` явно передано `-r5` → `Console->Execute("renderer renderer_r5")`.
   2. Інакше якщо в `Core.Params` явно передано `-r4` → `Console->Execute("renderer renderer_r4")`.
   3. Інакше якщо ім'я exe містить `anomalyvk` → `Console->Execute("renderer renderer_r5")`.
   4. Інакше якщо ім'я exe містить `anomalydx11` → `Console->Execute("renderer renderer_r4")`.
   5. Інакше прочитати `renderer ` з `user.ltx` (поточна поведінка за замовчуванням).

---

### Етап 2. Кросплатформна логіка конфігів лаунчера + unit-тест
**Файли:**
- `src/launcher/launcher_config.h` *(новий)*
- `src/launcher/launcher_config.cpp` *(новий)*
- `tests/launcher_config_contract.cpp` *(новий)*

**Задачі:**
1. Реалізувати модель `LauncherSettings` із завантаженням та збереженням `AnomalyLauncher.cfg` у 9-рядковому форматі, сумісному з оригіналом:
   - Рядок 1: `VK_R5` або `DX11` (при читанні legacy `DX8`/`DX9`/`DX10` безпечно мапити на `VK_R5` або `DX11` із попередженням).
   - Рядок 2: `AVX` / `NOAVX` (інформаційне поле сумісності формату).
   - Рядок 3: режим екрана (`0` = Fullscreen, `1` = Borderless Windowed, `2` = Windowed).
   - Рядок 4–5: ширина та висота (`vid_mode WxH`).
   - Рядок 6: `DBG` / `NODBG` (`-dbg`).
   - Рядок 7: індекс shadow map (`0..4` → `1536`, `2048`, `2560`, `3072`, `4096`).
   - Рядок 8: `SNDFIX` / `NOSNDFIX` (сумісність конфіга).
   - Рядок 9: `SNDPREFETCH` / `NOSNDPREFETCH` (`-prefetch_sounds`).
   - Опціональний рядок 10 (розширення Monolith-VK, безпечне для парсера): `R5THREAD` / `NOR5THREAD` (`r5_render_thread 1/0`).
2. Генерація `commandline.txt` у корені (CRLF на Windows):
   - `-r5` або `-r4`
   - `-smap1536` / `-smap2048` / `-smap2560` / `-smap3072` / `-smap4096`
   - `-dbg` (якщо увімкнено `Debug Mode`)
   - `-prefetch_sounds` (якщо увімкнено `Prefetch sounds`)
3. Точкове оновлення `appdata/user.ltx` зі збереженням усіх інших параметрів користувача:
   - `renderer renderer_r5` або `renderer renderer_r4`
   - `vid_mode <W>x<H>`
   - для `Fullscreen`: `rs_screenmode fullscreen`, `rs_fullscreen on`, `rs_borderless 0`
   - для `Borderless Windowed`: `rs_screenmode borderless`, `rs_fullscreen off`, `rs_borderless 1`
   - для `Windowed`: `rs_screenmode windowed`, `rs_fullscreen off`, `rs_borderless 0`
   - `r5_render_thread 1` / `0`
4. Допоміжні операції лаунчера:
   - `clear_shader_cache(root)`: рекурсивне видалення вмісту `appdata/shaders_cache/` без падіння, якщо директорія порожня або відсутня.
   - `restore_default_user_ltx(root)`: переміщення/бекап `appdata/user.ltx` → `appdata/user.ltx.old` (щоб рушій згенерував чистий конфіг при старті) або скидання лише графічних ключів при `Reset graphics settings`.
   - `verify_checksums_md5(root, progress_cb)`: читання `tools/checksums.md5` (формат `<md5> *<relative_path>`) та підрахунок MD5 для перевірки цілісності файлів (без блокування запуску `AnomalyVK.exe`, бо наші `bin/` і `gamedata/` відрізняються від ванілі).
5. Написати контрактний тест `tests/launcher_config_contract.cpp` (перевіряє round-trip `AnomalyLauncher.cfg`, генерацію `commandline.txt`, точкове оновлення `user.ltx` без затирання біндів, очищення кешу шейдерів, парсинг `checksums.md5`).

---

### Етап 3. Нативний Windows GUI `AnomalyLauncher.exe`
**Файли:**
- `src/launcher/anomaly_launcher_win.cpp` *(новий)*
- `src/launcher/anomaly_launcher.rc` *(новий)*
- `src/launcher/anomaly_launcher.manifest` *(новий)*

**Відповідність інтерфейсу до оригіналу (`AnomalyLauncher.exe` v1.0.5):**

| Група / Елемент | Оригінал Anomaly 1.5.3 | Реалізація Monolith-VK |
|---|---|---|
| Банер зверху | Вбудований банер `1024×768` | Завантаження `tools/Anomaly-1.5.3-Banner.png` через GDI+ із фолбеком на текстовий заголовок, якщо файл відсутній |
| Вибір рендерера | Radio: DX11 (R4), DX10 (R3), DX9 (R2), DX8 (R1) | Radio: **`Vulkan 1.4 (R5)`** *(дефолт)*, **`DirectX 11 (R4)`** |
| Режим екрана та роздільність | Dropdown: Fullscreen / Borderless Windowed / Windowed + список моніторних режимів | Ідентично: `EnumDisplaySettingsW` для списку роздільностей + 3 режими екрана |
| Shadow Map | `Shadow Map 1536 / 2048 / 2560 / 3072 / 4096` | Ідентично (`comboBoxShadowMap`) |
| Чекбокси графіки | `Reset graphics settings`, `Delete Shader Cache`, `Restore default user.ltx` | Ідентично |
| `Misc Settings` | `Debug Mode`, `Prefetch sounds`, `Support for AVX CPU`, `Sound problem workaround` | `Debug Mode`, `Prefetch sounds`, `R5 Render Thread` *(замість застарілих AVX/OpenAL-воркэраундів, які тепер вшиті в збірку)* |
| Кнопки дій | `Play S.T.A.L.K.E.R. Anomaly`, `Save Settings`, `Verify Installed Version` | Ідентично |

**Поведінка запуску:**
- Використовувати Wide Win32 API (`GetModuleFileNameW`, `CreateProcessW`) для підтримки довільних шляхів.
- При натисканні **`Play S.T.A.L.K.E.R. Anomaly`**:
  1. Зберегти `AnomalyLauncher.cfg`, `commandline.txt`, оновити `appdata/user.ltx`.
  2. Якщо відмічено `Delete Shader Cache` — очистити `appdata/shaders_cache/`.
  3. Обрати цільовий бінарник: `bin\AnomalyVK.exe` (для R5) або `bin\AnomalyDX11.exe` (для R4).
  4. Запустити процес через `CreateProcessW` із робочою директорією = корінь папки гри, передавши `-r5` або `-r4` + аргументи командного рядка лаунчера, і закрити лаунчер (`PostQuitMessage(0)`).
- Вбудувати в `anomaly_launcher.rc` іконку `src/xrEngine/stalker_cs.ico`, метадані `VS_VERSION_INFO` (`AnomalyLauncher.exe`) і маніфест Common Controls v6 + Per-Monitor DPI awareness.

---

### Етап 4. Нативний Linux-запускач `AnomalyVK`
**Файли:**
- `src/launcher/linux_launcher.cpp` *(новий)*

**Алгоритм:**
1. Отримати абсолютний шлях до самого себе через `readlink("/proc/self/exe", ...)` (з урахуванням росту буфера; fallback на `argv[0]`).
2. Визначити `root_dir = parent_path(self_path)` і виконати `chdir(root_dir.c_str())`.
3. Сформувати шлях `engine_path = root_dir / "bin" / "xrEngine"` і перевірити `access(engine_path, X_OK) == 0` (при помилці — зрозуміле повідомлення у `stderr` і вихід з кодом `1`).
4. Сформувати `argv`:
   - `argv[0]` = `engine_path`
   - якщо серед `argv[1..argc-1]` немає прапорця `-r*` (`-r5`, `-r4` тощо), додати `"-r5"`
   - скопіювати всі користувацькі аргументи `argv[1..argc-1]`
   - завершити `nullptr`
5. Викликати `execv(engine_path.c_str(), new_argv.data())`. При невдачі `execv` вивести `perror("execv")` і повернути `127`.

---

### Етап 5. Інтеграція у `CMakeLists.txt` та `tools/stage_anomaly_dir.sh`
**Файли:**
- `CMakeLists.txt`
- `tools/stage_anomaly_dir.sh`

**Задачі:**
1. У `CMakeLists.txt`:
   - Для Windows (`WIN32` у блоці `xrEngine`): додати ціль `AnomalyLauncher` (`WIN32`) з вихідними файлами `src/launcher/anomaly_launcher_win.cpp`, `src/launcher/launcher_config.cpp`, `src/launcher/anomaly_launcher.rc`. Лінкувати з `gdiplus`, `comctl32`, `user32`, `gdi32`, `shell32`, `advapi32`, `bcrypt` та `-static -static-libgcc -static-libstdc++`.
   - Для Linux (`XRAY_BUILD_LINUX_FULL_ENGINE`): додати ціль `AnomalyVK` із `src/launcher/linux_launcher.cpp` (лінкувати без зайвих залежностей, вихід у `${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/AnomalyVK`).
   - У секції тестів (`XRAY_ENABLE_TESTS`, Linux/Windows): додати `launcher_config_contract` і зареєструвати в `ctest`.
2. У `tools/stage_anomaly_dir.sh`:
   - Додати перевірку наявності `AnomalyLauncher.exe` (для `--platform windows`) та `AnomalyVK` (для `--platform linux`) перед модифікацією цільової директорії.
   - Для `windows`:
     - видалити застарілий `run_anomaly_vk.bat` (якщо лишився від попереднього деплою);
     - скопіювати `AnomalyLauncher.exe` у `$TARGET/AnomalyLauncher.exe`;
     - у `$TARGET/bin/` створити `AnomalyVK.exe` (з `xrEngine.exe`) та `AnomalyDX11.exe` (`cp -a --reflink=auto` з `AnomalyVK.exe` або `xrEngine.exe`);
     - створити `$TARGET/AnomalyLauncher.cfg` за замовчуванням (`VK_R5` / `2560x1440` / `smap4096`), якщо його ще немає.
   - Для `linux`:
     - видалити застарілий `run_anomaly_vk.sh` (якщо лишився від попереднього деплою);
     - скопіювати `AnomalyVK` у `$TARGET/AnomalyVK` (`chmod +x`);
     - зберегти `$TARGET/bin/xrEngine` та `$TARGET/bin/libdxcompiler.so`.
3. Оновити обидві директорії через `--sync-only`.

---

## 4. План верифікації

1. **Збірка та unit-тести:**
   ```sh
   cmake --preset linux-x64-release
   cmake --build --preset linux-x64-release --target xrEngine AnomalyVK launcher_config_contract
   ctest --preset linux-x64-release -R launcher_config_contract --output-on-failure

   cmake --preset windows-x64-cross-release
   cmake --build --preset windows-x64-cross-release --target xrEngine AnomalyLauncher
   ```
2. **Аудит згенерованих бінарників:**
   - Linux:
     ```sh
     file /home/hturuta/Stalker/Anomaly-Monolith-VK-Linux/AnomalyVK
     ldd /home/hturuta/Stalker/Anomaly-Monolith-VK-Linux/AnomalyVK
     ```
     Очікувано: `ELF 64-bit LSB ... executable`, 0 рядків `not found`.
   - Windows:
     ```sh
     file /home/hturuta/Stalker/Anomaly-Monolith-VK-Windows/AnomalyLauncher.exe
     x86_64-w64-mingw32-objdump -p /home/hturuta/Stalker/Anomaly-Monolith-VK-Windows/AnomalyLauncher.exe | grep "DLL Name"
     ```
     Очікувано: `PE32+ executable (GUI) x86-64`, у списку імпорту лише системні Windows DLL (`KERNEL32`, `USER32`, `GDI32`, `gdiplus`, `COMCTL32`, `SHELL32`, `ADVAPI32`, `bcrypt`) — жодних `libstdc++-6.dll` чи `libgcc_s_seh-1.dll` у корені.
3. **Фінальний деплой і перевірка структури обох папок:**
   ```sh
   /home/hturuta/Stalker/anomaly-monolith-vk/tools/stage_anomaly_dir.sh --sync-only --platform linux --target /home/hturuta/Stalker/Anomaly-Monolith-VK-Linux
   /home/hturuta/Stalker/anomaly-monolith-vk/tools/stage_anomaly_dir.sh --sync-only --platform windows --target /home/hturuta/Stalker/Anomaly-Monolith-VK-Windows
   ```
   - Переконатися, що `run_anomaly_vk.sh` і `run_anomaly_vk.bat` відсутні.
   - У `Anomaly-Monolith-VK-Linux/` є виконуваний `AnomalyVK` у корені та `bin/xrEngine`, `bin/libdxcompiler.so`.
   - У `Anomaly-Monolith-VK-Windows/` є `AnomalyLauncher.exe` у корені та `bin/AnomalyVK.exe`, `bin/AnomalyDX11.exe` + 12 runtime DLL + `alsoft.ini`.
4. **Жива перевірка:**
   - На Windows / під Proton: відкрити `AnomalyLauncher.exe`, змінити налаштування, натиснути `Save Settings`, перевірити оновлення `AnomalyLauncher.cfg`, `commandline.txt`, `appdata/user.ltx`, потім натиснути `Play` (окремо для `Vulkan 1.4 (R5)` і `DirectX 11 (R4)`).
   - На Linux: запустити `./AnomalyVK` із зовнішньої директорії (наприклад, із `$HOME`) і переконатися в `appdata/logs/xray_*.log`, що `using fs-ltx` вказує на `/home/hturuta/Stalker/Anomaly-Monolith-VK-Linux/fsgame.ltx`, а активний рендерер — `renderer_r5`.

---

## 5. Ризики та мітигація

| Ризик | Причина | Мітигація |
|---|---|---|
| **GDI+ / шрифти лаунчера під Proton/Wine** | Деякі версії Wine інакше масштабують системний шрифт діалогів без `NONCLIENTMETRICS` | Використовувати `SystemParametersInfoW(SPI_GETNONCLIENTMETRICS)` (`lfMessageFont`), маніфест Common Controls v6 і тестовий прогін під `.proton-r5` |
| **Не-ASCII символи у шляху до папки гри на Windows** | ANSI `CreateProcessA` може зламатися на кириличних/юнікодних шляхах | Виключно Wide API (`wchar_t`, `GetModuleFileNameW`, `CreateProcessW`, `_wfopen`) для всіх операцій у `anomaly_launcher_win.cpp` та `launcher_config.cpp` |
| **Невідповідність `tools/checksums.md5` при `Verify Installed Version`** | У `Anomaly-Monolith-VK-Windows` замінено `bin/` і накладено `gamedata/` | Показувати коректний звіт (`OK` / `Modified (Monolith-VK)` / `Missing`) без блокування кнопки `Play` |
| **Дублювання розміру `AnomalyVK.exe` та `AnomalyDX11.exe`** | Кожен бінарник важить ~65 МБ | На btrfs використовувати `cp --reflink=auto` у `stage_anomaly_dir.sh`; автодетект за іменем файла дозволяє тримати єдиний скомпільований образ без окремої лінковки двох `.exe` |

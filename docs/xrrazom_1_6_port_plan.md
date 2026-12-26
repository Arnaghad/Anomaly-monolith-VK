# План перенесення важливих змін із xrRazom 1.6 до Monolith-VK

## База порівняння

- **Цільовий репозиторій:** `anomaly-monolith-vk`, гілка `feat/xrrazom-lan`, коміт `a846672`.
- **Донор:** [Riabkov/xray-monolith-xrRazom](https://github.com/Riabkov/xray-monolith-xrRazom), тег `v1.6` (`8fe4b7aa`, 2026-12-26).
- **Обсяг:** критичні виправлення рушія, стабільність кооперативної сесії, UX/HUD та Lua API із `xrRazom 1.6` (без патчів під GAMMA-моди та моди на транспорт — дизайн останніх лишився в окремій гілці `docs/zone-cars-design`).
- **Супутні плани:** [upstream_2026_12_21_port_plan.md](upstream_2026_12_21_port_plan.md), [xrrazom_feature_gap_plan.md](xrrazom_feature_gap_plan.md).

## Що вже перенесено

- **База Modded Exes `2026.12.21`** ([upstream_2026_12_21_port_plan.md](upstream_2026_12_21_port_plan.md)): `set_bone_visible` (#936 / X42–X43), оптимізація колбеків `axr_main` (#901 / X44), `scheduled_time_limit` (#856), `CUISequencer` (#937 / X6), `get_motion_length` (#969), а CPU affinity та `UCalc_Time` fence уже мають кросплатформенні аналоги.
- **Голосовий чат (Етап 10)** ([xrrazom_feature_gap_plan.md](xrrazom_feature_gap_plan.md)): Opus 1.6.1, RNNoise 0.2, рація, перешкоди, резервування 9 джерел OpenAL, `device_generation()` / `reverb_slot()`, HUD та рух губ.
- **Фундамент кооперативу (Етапи 1–8)**: розбиті заголовки `bridge/xrr_bridge_*.h`, таблиця [xrr_msg_table.h](../src/xrGame/xrRazom/net/xrr_msg_table.h) із `dir`/`reach`/`scope`, `xrr::tick_level()` у `CLevel::OnFrame`, `lag_ms` у `PlayerState`, `PDA_STASH_REVEAL` із ролом рідкісної схованки на хості, `XRR_BUILD_TAG` у handshake та фікс `map_NETID` (`X30`).

## Що не переносити

- DX11-специфічні підсистеми upstream (IXRay Grass Instancing, SSS 24, Streamline/DLSS, Shader Bus v8) — для `-r5` відповідні можливості реалізуються у Vulkan RHI.
- Міграцію на Visual Studio 2026 / MSBuild та MSYS/CI-пайплайн Windows release-бандлів донора.
- Дослівний рефакторинг `XrrNetManager` (#120–#122) — поточний C++23 порт (`LanSession` + `xrr_engine_session.cpp`) уже чистіше структурований.
- Патчі під сторонні GAMMA-моди (`Project INVERNO`, `Hideout Furniture`, `GAMMA 0.9.5.1`, `Prone Fix`, `Tacticoolness`) і транспортні моди.

---

## Етап A. Критичні виправлення рушія (високий пріоритет)

Малообсяжні виправлення дефектів, підтверджених у поточному коді `anomaly-monolith-vk` (актуальні і для соло, і для коопу).

- [x] **Windows EFX-баг `m_is_supported` (`X41`):** у [SoundRender_CoreA.cpp](../src/xrSound/SoundRender_CoreA.cpp#L86-L152) та [SoundRender_Core.h](../src/xrSound/SoundRender_Core.h#L33) прибрати `#ifndef _WIN32` навколо `m_is_supported = false` і скидати прапор при помилці в `LoadEffect()` (захищає `reverb_slot()` і голосовий чат на Windows при `switch_device` або збої EFX).
- [x] **Release null-deref у шерингу пам'яті NPC (`X38`):** у [memory_manager.cpp](../src/xrGame/memory_manager.cpp#L352-L380) після `make_object_visible_somewhen(enemy)` додати `if (!obj) return;` перед розіменуванням `obj` (запобігає крешу в release при знищенні ворога в момент шерингу пам'яті).
- [x] **Захист вводу в текстових полях (`#139` / `X39`, `X40`, `E13`):**
  - У [Level_input.cpp](../src/xrGame/Level_input.cpp#L170-L185) централізовано перенаправляти клавіатурні press/hold (і release лише для перехоплених клавіш через per-key bitset) в UI, доки активний `CUICustomEdit` (`IsAnyInputFocused()`), залишаючи робочим скріншот — замість точкових перевірок лише для `kXRR_VOICE_PTT` і `kXRR_SET_CAMP`.
  - У [UIMessageBoxEx.cpp](../src/xrGame/ui/UIMessageBoxEx.cpp#L98-L106) заборонити `DIK_SPACE` підтверджувати діалог, коли фокус у полі вводу.
  - У [UIMessageBox.cpp](../src/xrGame/ui/UIMessageBox.cpp) для `direct_ip` діалогів одразу фокусувати поле вводу й закривати діалог по `Esc`.
- [x] **Пакет кооп-/соло-фіксів рушія (`X31`–`X37`, `58798d33`):**
  - `X32`: у [Actor_Network.cpp](../src/xrGame/Actor_Network.cpp#L775) обнуляти `crash_saving::save_impl` лише при `this == g_actor` (інакше видалення `CXrrPeerAvatar` при виході напарника вимикає crash-save на хості).
  - `X33`: у [monster_enemy_manager.cpp](../src/xrGame/ai/monsters/monster_enemy_manager.cpp#L243-L255) перевіряти будь-якого `smart_cast<const CActor*>(enemy)`, а не лише `Actor()`.
  - `X34` + `58798d33`: у [Weapon.cpp](../src/xrGame/Weapon.cpp#L2309) додати `if (!IsZoomed()) return;` у `OnZoomOut()` (ніж не скидає приціл/DOF), ігнорувати запис локальних глобалів прицілювання (`UpdateZoomParams`, `SetZoomType`, `UpdateUIScope`, `InitAddons`) для зброї чужих аватарів і врахувати напарників у `CStalkerPropertyEvaluatorPlayerOnThePath`.
  - `X35`: у [WeaponMagazinedWGrenade.cpp](../src/xrGame/WeaponMagazinedWGrenade.cpp#L87-L96) зберігати підствольну гранату та її тип через офлайн/сейв без псування основних набоїв.
  - `X36`: у [Weapon.cpp](../src/xrGame/Weapon.cpp#L1119) відновлювати `m_cur_scope` із CSE для всіх стволів із кількома `scopes_sect` (з перевіркою меж).
  - `X37`: у [ai_stalker.cpp](../src/xrGame/ai/stalker/ai_stalker.cpp#L846) ставити `BoneCallback` на `bip01_head` лише живому сталкеру з перевіркою `BI_NONE`; у [PHCaptureInit.cpp](../src/xrPhysics/PHCaptureInit.cpp#L45) допускати захват лише кісток із physics callback (перевірити сумісність із Bullet3).
  - `X31`: додати null-перевірку `pIItem->object().H_Parent()` в [Inventory.cpp](../src/xrGame/Inventory.cpp#L943).

**Верифікація Етапу A:**
- `ctest --preset linux-x64-pal-release --output-on-failure` (включно з `h5_physics_bullet_parity_contract`).
- Збірка та тести `linux-x64-xrrazom-release` і крос-збірка `windows-x64-cross-xrrazom-release`.
- Ручна перевірка: друк у чаті/діалогах не тригерить ігрові бінди, F9, Pause і консоль; `Space` не підтверджує `msg_box` із фокусом у полі вводу.

---

## Етап B. Стабільність кооперативної сесії та синхронізації предметів

- [x] **Дозволені дії при пораненні (`#164`):** використати `xrr_wounded_input_blocked` для перевірки `IR_OnKeyboardPress`/`Hold`/`Release` і `IR_OnMouseWheel` у [Level_input.cpp](../src/xrGame/Level_input.cpp) до Lua-колбеків і залишати активними лише рух, камеру, присідання, ліхтар, ПНБ, системні клавіші та кооп-клавіші (`kXRR_VOICE_PTT`, чат, мітки).
- [x] **Буферизація `ITEM_STATE` до клієнтського спавну (`#140`):** у [xrr_item_sync.cpp](../src/xrGame/xrRazom/sync/xrr_item_sync.cpp) додати чергу відкладених `ITEM_STATE` (до 120 кадрів, поки клієнтський `CObject` ще не з'явився у `Level().Objects`), щоб стан свіжого луту не відкочувався до 100% на повільнішому клієнті.
- [x] **`scope_section` та `xrr_on_item_data_applied` (`#133`):** у [xrr_item_wire.h](../src/xrGame/xrRazom/sync/xrr_item_wire.h) додати передачу назви секції прицілу (`scope_section`) і викликати Lua-колбек `xrr_on_item_data_applied(id)` після застосування `se_data` (підняти `XRAY_XRRAZOM_BUILD_TAG`).
- [x] **Закриття з'єднання при переповненні буфера відправки (`#129`):** у [xrr_gns_transport.cpp](../src/xrGame/xrRazom/net/xrr_gns_transport.cpp#L136) та [xrr_lan_session.cpp](../src/xrGame/xrRazom/net/xrr_lan_session.cpp) розрізняти `k_EResultLimitExceeded` на надійних пакетах і явно закривати з'єднання з `ui_xrr_err_connection_lost` замість тихої втрати повідомлень.
- [x] **Утримання `HELLO` під час save/load хоста (`#124`):** не відповідати на `HELLO` зі старого світу впродовж вікна `on_host_quick_load_begin()`.
- [x] **Відкладені нагороди під час завантаження напарника (`#129`):** буферизувати `QUEST_REWARD` / `MONEY_TRANSFER` / `STAT_INCREMENT` / `ACHIEVEMENT_EARNED`, отримані під час завантаження, і застосовувати одноразово після відновлення персонажа.
- [x] **Автозбереження хоста для нового персонажа (`#149`):** у [xrr_engine_session.cpp](../src/xrGame/xrRazom/xrr_engine_session.cpp) через 5 с після створення нового персонажа гостя виконувати `save <ім’я> - autosave`. Кожен новачок перезапускає таймер. Зміна рівня або завантаження скидає його. Повторний запит того ж слота від скрипта гостя об’єднується із запланованим або щойно виконаним збереженням.
- [x] **Розбиття стартових набоїв за `box_size` (`#145`):** під час видачі `choice.loadout` на гості у [xrr_core.script](../gamedata/scripts/xrr_core.script) врахувати сумарну кількість набоїв для всіх вибраних стволів, щоб стартові набої розбивалися на коробки по `box_size` і не обрізалися після першого переходу.

**Верифікація етапу B**

- Linux і MinGW зібрано з тегом `1.5-mvk.31`. Для наявного кешу CMake обидва пресети конфігурувати з `-DXRAY_XRRAZOM_BUILD_TAG=-mvk.31`. Попередній тег несумісний через зміну формату `ITEM_STATE`.
- `ctest --preset linux-x64-xrrazom-release --output-on-failure -j 4` пройшов 55/55. `xrr_lan_session_smoke` перевіряє очікування до 120-го кадру, часткові оновлення, скасування після видалення, таймер новачка, утримання `HELLO`, переповнення через тестовий транспорт і видачу нагород після `PEER_LIVE`. `xrr_world_rows_contract` перевіряє секцію прицілу, `xrr_world_sync_contract` перевіряє запис `se_object` до виклику колбека, `xrr_lan_character_contract` перевіряє повні й неповні коробки та відновлення `default_faction`.
- Під Wine пройшли Windows-тести `xrr_handshake_contract`, `xrr_world_rows_contract` і `xrr_lan_session_smoke`.
- В обох живих сесіях (хост R5 із гостем R5 та хост R5 із гостем R4 під Wine) новий персонаж підібрав `wpn_pm` зі станом 37% і скриптовими даними. Після завантаження автозбереження хоста й повторно після переходу з Бару на Кордон у гостя відновилися всі 20 предметів і 62 набої в чотирьох коробках. Фракція `dolg` і баланс 1400 збереглися. Після переходу обидва гравці змогли надіслати й отримати повідомлення в чаті.
- Під час одночасного запуску двох тестових пар один процес хоста завершився з `SIGSEGV` до відкриття LAN. Стек містив `vulkan_backend::upload_texture` і `_Unwind_RaiseException`. Причину збою R5 не встановлено.
- У стані `downed` дозволено рух навприсядки без спринту й стрибків. У стані `respawning` рух заблоковано. Окремо перевірити вручну клавіші пораненого та відображення модульного прицілу.

---

## Етап C. Приєднання з живої гри та мережевий тік у меню

- [x] **Обробка кадрів у меню (`#131`).** [CMainMenu::OnFrame](../src/xrGame/MainMenu.cpp) викликає `xrr::tick_menu()`. Транспорт уже опитується в `Device::on_idle()`. Поки хост чекає на першого гостя, світ залишається на паузі. Після підтвердження з’єднання меню повертає `CLevel` у `seqFrame`, щоб обробляти ігрові події та завершити вхід гостя. Після відключення останнього гостя меню знову ставить гру на паузу.
- [x] **Приєднання з одиночної гри (`#134`).** Кнопка «Приєднатися» у [меню паузи](../gamedata/scripts/modxml_xrr_lan_menu.script) відкриває поле адреси. Запрошення Steam відкриває меню під час гри. Для LAN і Steam [LanSession](../src/xrGame/xrRazom/net/xrr_lan_session.cpp) виконує `join_trial`. Рушій вивантажує локальний світ лише після `HELLO_ACCEPTED`, зберігаючи з’єднання для вибору персонажа або повернення в сесію.
- [x] **Стан підключення в C++ (`#147`).** `xrrazom_lan.is_connecting()` відстежує вихідне підключення та перевірку сумісності. Esc, «Назад» і «Скасувати» викликають `cancel_connect()`. Після підтвердження хоста цей виклик залишає сесію відкритою.

**Верифікація етапу C**

- Зібрано Linux і Windows MinGW Release. CTest Linux пройшов 55/55. Під Wine пройшов Windows-тест `xrr_lan_session_smoke`. Протокол не змінився, тег залишився `1.5-mvk.31`.
- `xrr_lan_session_smoke` перевіряє одноразове підтвердження `join_trial`, відмову через несумісність конфігурацій, скасування та умову повернення рівня в обробку кадрів. `xrr_lan_menu_contract` перевіряє обидві розкладки меню, Esc, запрошення Steam і симетрію 179 ключів `eng` та `ukr` у `ui_xrr_lan.xml`.
- У живих сесіях R5 ↔ R5 та R5 ↔ R4 під Wine гість завантажив власне збереження в Барі, скасував першу спробу й успішно повторив підключення. Хост отримав `PEER_LIVE` з відкритим меню Esc. Обидві пари перевірили вибір персонажа та двосторонній чат. У гостя R4 перше відкриття меню після входу пройшло без повторного діалогу підключення.
- У живій перевірці R5 тестовий хост відхилив запит через `ui_xrr_err_config_mismatch`. Одночасне закриття діалогу й меню з Lua виявило збій у [CDialogHolder::OnFrame](../src/xrGame/UIDialogHolder.cpp). Виправлено обхід списку, який очищався під час `Update()`. У повторному запуску гра відновилася в Барі з тим самим персонажем і балансом 1400.
- Запрошення Steam перевірено через тестовий транспорт і Lua. Реальний оверлей Steam з двома обліковими записами не перевірено.

---

## Етап D. Покращення HUD та QoL із паритетом Vulkan R5 / DX11 R4

- [x] **ADS-адаптація пінгів і неймплейтів + дистанція згасання (`#162`):**
  - Додати налаштування `xrr_ads_overlay_alpha` (`0..100%`, дефолт `15%`) і `xrr_nameplate_distance` (`0..300 м`, дефолт `0` = без ліміту) у [xrr_settings.h](../src/xrGame/xrRazom/core/xrr_settings.h) та [modxml_xrr_options.script](../gamedata/scripts/modxml_xrr_options.script).
  - У [xrr_lan_hud.script](../gamedata/scripts/xrr_lan_hud.script) (або в єдиному C++ HUD-пасі в `CHUDManager::RenderUI`) плавно підіймати пінги й неймплейти біля центру під час прицілювання, зменшувати альфу, відсікати далекі неймплейти до проєкції та не малювати їх у PiP-прицілах (`-r5` і `-r4`).
- [x] **Вибір кількості у `Send To` та групові сповіщення (`#158`):** додати діалог вибору кількості для передачі стеків (першими йдуть предмети в найкращому стані) та об'єднання серії сповіщень отримувача з назвами предметів (наприклад, `Bandage x3, Medkit`).
- [x] **Нативний індикатор утримання з кільцем прогресу (`CHoldProgress`, `E12`):**
  - Додати `CHoldProgress` у [HUDManager.cpp](../src/xrGame/HUDManager.cpp) + Lua API `level.show_hold_progress(text, progress)` і замінити ним плоску смужку `rescue_bg/rescue_fill` у [xrr_lan_hud.script](../gamedata/scripts/xrr_lan_hud.script).
  - Малювати кільце виключно через стандартний `UIRender` у `CHUDManager::RenderUI` — для автоматичної роботи в `begin_presentation_pass` (`-r5`) і в `-r4` без специфічних DX11-викликів.

**Верифікація Етапу D:**
- Linux (`linux-x64-xrrazom-release`) та Windows MinGW (`windows-x64-cross-xrrazom-release`) зібрані з новим тегом `1.5-mvk.32` (додано `ItemIntentOp::peer_give` у `ITEM_INTENT` для передачі предметів між гравцями). Windows-збірка завершилася з кодом `0`.
- `ctest --preset linux-x64-xrrazom-release` пройшов **55/55**: `xrr_handshake_contract` (`1.5-mvk.32`), `xrr_world_rows_contract` (round-trip та валідація `peer_give` зі станом/модульним прицілом/коробками набоїв), `xrr_lan_session_smoke` (маршрутизація `peer_give` G1 → Host → G2), `xrr_lan_menu_contract` (симетрія ключів `eng`/`ukr` у `ui_xrr_lan.xml` без `rus/`), `xrr_stage7_10_scripts_contract` (залежність рядка `xrr_nameplate_distance` від `xrr_show_names`, дистанційне згасання та відсікання до `world2ui_with_depth`, ADS-згасання/підйом, `level.show_hold_progress`, ін'єкція `msg_box_xrr_amount`, `Send To` для одиночного предмета та стека з найкращим станом першим, групування сповіщень `Bandage x2, Medkit`), `h1_source_hygiene_contract`.
- **Живе тестування (поверх фінального білду `1.6-mvk.33`):** під час першого живого запуску виявлено й виправлено пропущені виклики `Console->AddCommand(&cmd_nameplate_distance)` та `Console->AddCommand(&cmd_ads_overlay_alpha)` у [xrr_settings.cpp](../src/xrGame/xrRazom/core/xrr_settings.cpp). Після перезбірки Linux і Windows усі 3 пари повернули `ALL_PASS` (`host=0 guest=0`, без `FATAL`, Lua-трейсбеків чи збоїв): Linux `-r5` ↔ Linux `-r5` (порт `27031`), Linux `-r5` ↔ Windows Proton `-r5` (порт `27032`) та Linux `-r5` ↔ Windows Proton `-r4` DX11 (`xrRender_R4.dll`, порт `27033`). Підтверджено дефолти й консольне оновлення налаштувань (`np=0/120`, `ads=15/25`), `CHoldProgress`, `msg_box_xrr_amount` `SetHost`/`GetHost`, групування подарунків (`Bandage x2, First-aid kit`) та зворотну передачу (`Anti-radiation drugs`).
- Окремо потрібна ручна візуальна перевірка у Vulkan `-r5` та DX11 `-r4` для 3DSS/PiP-прицілів.

---

## Етап E. Опційні фічі та розширення API для модів

- [x] **Колесо жестів і третя особа (`#168`, `d40735ff`):** додати `kXRR_EMOTE` в [xr_level_controller.h](../src/xrGame/xr_level_controller.h), плавну орбітальну камеру в `CActor`/`CCameraLook`, фазовий секвенсор поверх `PEER_ANIM` та Lua-колесо (без зміни протоколу; самі OMF-анімації жестів підключаються опційно).
- [x] **Скриптовий порятунок поранених (`#143`):** додати підкоманду `SCRIPT_RESCUE` у `WOUNDED_STATE`, Lua API `request_scripted_rescue(player, rescuer_name)` та колбек `xrr_on_player_wounded_changed(netid, wounded, reason)`.
- [x] **Сумісність Lua-глобалів і версія `1.6`:** експортувати `XrrHosting`, `XrrOwnsWorld`, `XrrPeering` у [xrr_core.script](../gamedata/scripts/xrr_core.script) (для простішого порту сторонніх патчів під 1.6) і підняти базову версію в [xrr_handshake.cpp](../src/xrGame/xrRazom/net/xrr_handshake.cpp#L67) з `"1.5"` на `"1.6"` (одночасно оновивши `XRAY_XRRAZOM_BUILD_TAG` і контрактний тест handshake).

**Верифікація Етапу E:**
- Linux (`linux-x64-xrrazom-release`) та Windows MinGW (`windows-x64-cross-xrrazom-release`) зібрані з версією `1.6-mvk.33`. Windows-збірка завершилася з кодом `0`.
- `ctest --preset linux-x64-xrrazom-release` пройшов **55/55**: `xrr_handshake_contract` (`1.6-mvk.33`), `xrr_player_wire_contract` (round-trip і валідація `WoundedSub::script_rescue`, скриптового `exit`, `SquadLifeArbiter::request_scripted_rescue` та фазових тегів `PEER_ANIM`), `xrr_lan_session_smoke` (`peer_give`, `script_rescue`, скриптовий `exit`, фазовий `PEER_ANIM`), `xrr_lan_menu_contract` (симетрія ключів `eng`/`ukr` у `ui_xrr_lan.xml` без `rus/`), `xrr_stage7_10_scripts_contract` (3 кейбінди включно з `kb_xrr_emote`, `XrrHosting`/`XrrPeering`/`XrrOwnsWorld`, `xrr_on_player_wounded_changed`/`xrr_on_actor_revived`, `UIEmoteWheel` і `xrr_on_emote_view`), `h1_source_hygiene_contract`.
- **Живе тестування (3 пари, після фіксу `xrr_settings.cpp`):** Linux `-r5` ↔ Linux `-r5` (`27031`), Linux `-r5` ↔ Windows Proton `-r5` (`27032`) та Linux `-r5` ↔ Windows Proton `-r4` DX11 (`27033`, `api=Direct3D 11`) — усі `ALL_PASS` (`host=0 guest=0`, без `FATAL`, `stack traceback` чи крешів). Підтверджено `kXRR_EMOTE`, відкриття/закриття колеса, орбітальний glide і повернення камери, сумісність глобалів (`XrrHosting`/`XrrPeering`/`XrrOwnsWorld`), фазовий `peer-anim` (`norm_idle_0 -> out` і `released from out - exit` на акторі й аватарці напарника, безпечний пропуск відсутнього `xrr_leer_wave`), обидва раунди `SCRIPT_RESCUE` (`LiveMedic` / `HostMedic`, відмова піру, відмова стоячому персонажу).
- Окремо потрібна ручна візуальна перевірка жестів із опційним OMF-паком та 3DSS/PiP-прицілів у `-r5` / `-r4`.

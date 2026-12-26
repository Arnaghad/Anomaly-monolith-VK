# План реалізації: відродження учасників скваду біля табору / входу локації та виправлення механіки поранення й смерті (`xrRazom`)

## 1. Цільова поведінка

У кооперативній сесії (коли в грі активні щонайменше 2 живі гравці — хост + ≥1 `saw_peer_live` гість; у соло-грі без гостей зберігається ванільна поведінка):

1. **Універсальний життєвий цикл для БУДЬ-ЯКОЇ смерті** (кулі, мутанти, аномалії, кровотеча, радіація, псі-удар, голод/спрага, падіння, вибухи, дружній вогонь, скриптові вбивства):
   - **Етап 1 — `downed` (30 с)**: гравець падає пораненим, втрачає можливість рухатися/стріляти/лікуватися; напарник може підняти його аптечкою (утримання `F` 2.5 с у радіусі 2.5 м).
   - **Етап 2 — `respawning` (30 с)**: якщо за 30 с не встигли підняти або гравця добили у стані `downed`, він переходить у 30-секундне очікування відродження **без виклику `CActor::Die()`** (екран затемнюється, керування заблоковане, повна невразливість, зворотний відлік у HUD).
   - **Етап 3 — `respawn`**: через 30 с гравець відроджується з **100% здоров'я** (без ран/радіації/псі-дебафів) і **тільки з пістолетом** у визначеній хостом точці:
     1. Біля багаття (`CZoneCampfire`), яке сквад окремою кнопкою позначив як **табір**, якщо цей табір на **поточній локації**.
     2. Інакше (табору немає або він на іншій локації) — у точці **останнього входу на поточну локацію** (`last_level_entry`).
     3. Fallback (перший старт гри або старий сейв без збереженого входу) — стартова позиція актора хоста на рівні.
2. **Окрема кнопка табору біля багаття**: при наближенні до `CZoneCampfire` (≤ 3.0 м) у HUD з'являється підказка з окремою перенастроюваною клавішею (`xrr_set_camp`, за замовчуванням `H`), щоб не конфліктувати з `F` (розпалювання багаття / підняття напарника).
3. **Втрата спорядження при відродженні**: у гравця залишається лише пістолет (деталі системних винятків — у розділі 4) та 100% здоров'я.
4. **Повна загибель скваду (Squad Wipe)**: щойно серед усіх активних гравців у сесії не лишається жодного в стані `alive` (`standing_count == 0`, тобто всі одночасно `downed` або `respawning`) — хост миттєво оголошує `squad_wipe`, на всіх клієнтах (хост + гості) спрацьовує реальна смерть `CActor::Die()` → `start_tutorial("game_over")` і завантаження останнього збереження.

---

## 2. Виявлені проблеми в поточному коді, які виправляє цей план

| # | Проблема в поточному коді | Де знаходиться | Як виправляємо |
|---|---|---|---|
| 1 | `on_local_actor_hit_clamp()` викликається в `CActor::Hit()` **до** розрахунку броні/імунітетів, а DoT (кровотеча, радіація, псі, голод), `PEER_ACTOR_HIT` і `KillEntity` його повністю оминають | `src/xrGame/Actor.cpp` (`CActor::Hit`), `src/xrGame/xrRazom/xrr_engine_session.cpp` (`PEER_ACTOR_HIT`) | Перенести перехоплення в `CEntityCondition::UpdateCondition()` (після броні/імунітетів/DoT) + `CEntity::KillEntity()` (до `ACTOR_BEFORE_DEATH_CALLBACK` / `GE_DIE`) + `PEER_ACTOR_HIT` через `ChangeHealth` |
| 2 | Поранений гравець (`local_wounded`) може бігати, стріляти й сам лікуватись; `xrr_mstate_wounded` оголошений, але ніде не використовується | `src/xrGame/xrRazom/player/xrr_player_wire.h`, `src/xrGame/ActorInput.cpp`, `src/xrGame/Actor_Movement.cpp` | Заблокувати рух/зброю/предмети/діалоги в `downed` і `respawning`, передавати `xrr_mstate_wounded` у `PLAYER_STATE` та відображати поранену позу в `CXrrPeerAvatar` |
| 3 | При порятунку аптечкою рани (`CWound`) не очищаються — гравець із 30% HP може одразу знову впасти від кровотечі | `src/xrGame/xrRazom/xrr_engine_session.cpp` (`WoundedExitReason::rescued`) | При `rescued` викликати `conditions().ClearWounds()` та обнуляти негативну `m_fDeltaHealth` |
| 4 | При таймауті bleedout гостя хост шле `PLAYER_DIED` іншим, але сам не ставить `peer.dead = true` і не оновлює локальний аватар, чекаючи зворотний `PLAYER_DIED` (після чого розсилає його вдруге) | `src/xrGame/xrRazom/xrr_engine_session.cpp` (`host_rescue_arbiter.tick`) | Єдиний авторитетний перехід хоста `downed → respawning` (`WoundedSub::respawn_wait`) із миттєвим оновленням стану піра й аватара на хості та всіх клієнтах без дублювання `PLAYER_DIED` |
| 5 | `on_level_unload()` та `SESSION_RESET` не очищають `local_wounded`, `local_bleedout_ms`, `wounded_player_ids` і `host_rescue_arbiter` | `src/xrGame/xrRazom/xrr_engine_session.cpp` (`on_level_unload`, `sync_world_join`) | Додати окрему функцію `reset_level_life_state()` і викликати її в `on_level_unload()` та при `SESSION_RESET` (не зачіпаючи `squad_camp` і `last_level_entry`) |
| 6 | Аномалії-гравітаційники (`CBaseGraviZone` / `CMincer`) можуть хапати й розривати актора під час `downed` / `respawning` | `src/xrGame/GraviZone.cpp`, `src/xrGame/Mincer.cpp` | Ігнорувати локального актора в `AffectPullAlife`, коли він у `downed` або `respawning` |
| 7 | Перепідключення під час `downed`/`respawning` може обходити втрату спорядження або не запускати перевірку Squad Wipe | `src/xrGame/xrRazom/xrr_engine_session.cpp` (`take_disconnected_peers`) | При `disconnect` перевіряти `standing_count == 0` → Squad Wipe; якщо пір вийшов у стані `respawning`, фіксувати в `PeerRecord` прапор штрафу/очищення інвентарю до пістолета й позицію респавну |

---

## 3. Протокол, моделі стану та сумісність

Щоб зберегти незмінним порядок рядків і відбиток `src/xrGame/xrRazom/net/xrr_msg_table.h` (`0xFE5FB506`), нові підподії розширюють існуюче повідомлення `MessageType::WOUNDED_STATE` (надійний канал, `dir=ANY`, `reach=READY`), а для захисту від несумісних старих клієнтів піднімається `XRAY_XRRAZOM_BUILD_TAG` у `CMakeLists.txt` з `"-mvk.29"` до `"-mvk.30"`.

### 3.1. Розширення `src/xrGame/xrRazom/player/xrr_player_combat.h`
- Константи:
  - `default_bleedout_ms = 30'000u` (Етап 1 — поранення)
  - `default_respawn_wait_ms = 30'000u` (Етап 2 — очікування респавну)
  - `respawn_grace_ms = 2'500u` (захист від миттєвої спавн-шкоди після появи)
- Нові переліки та структури:
  - `enum class PlayerLifeState : std::uint8_t { alive = 0, downed = 1, respawning = 2, wiped = 3 };`
  - `enum class RespawnDestKind : std::uint8_t { camp = 0, level_entry = 1, fallback = 2 };`
  - Розширення `WoundedSub`:
    - наявні: `enter = 0`, `exit = 1`, `rescue_request = 2`, `rescue_result = 3`, `script_rescue = 4`
    - нові:
      - `finish_off = 5` (peer → host: поранений отримав летальне добивання → перевести у `respawning`)
      - `respawn_wait = 6` (host → all: `target_id`, `respawn_ms = 30000`, `dest_kind`)
      - `respawn_execute = 7` (host → all: `target_id`, `gvid`, `lvid`, `pos(x,y,z)`, `yaw`, `dest_kind`)
      - `squad_wipe = 8` (host → all: усі гравці недієздатні → реальний `CActor::Die()` → `game_over`)
      - `camp_set_request = 9` (peer → host: `campfire_id`)
      - `camp_sync = 10` (host → all / on join: `campfire_id`, `actor_id` (хто встановив), `level_name`, `gvid`, `lvid`, `pos(x,y,z)`, `yaw`)
  - Валідація на хості (`xrr_lan_session.cpp`): заборонити клієнтам надсилати host-only підтипи `rescue_result`, `script_rescue`, `respawn_wait`, `respawn_execute`, `squad_wipe`, `camp_sync` (неприпустиме повідомлення → `drop_host_peer`).
- Заміна `RescueArbiter` на `SquadLifeArbiter` (зворотно сумісна логіка для 1-аптечкового арбітражу + нові стани):
  - Зберігає стан (`PlayerLifeState`, `bleedout_ms_left`, `respawn_ms_left`, `rescue_granted_to`) для кожного активного гравця.
  - Методи:
    - `enter_downed(target_id, bleedout_ms, active_squad_ids)` → повертає `{entered, squad_wiped}`
    - `request_rescue(target_id, rescuer_id, medkit_section)` → `bool` (лише якщо `target` у `downed` і `rescuer` у `alive`)
    - `complete_rescue(target_id)` → повертає гравця в `alive`
    - `force_respawn_wait(target_id, respawn_ms, active_squad_ids)` → `{transitioned, squad_wiped}` (для добивання в `downed`)
    - `tick(dt_ms, active_squad_ids)` → повертає структуру `{ std::vector<u64> entered_respawn_wait; std::vector<u64> ready_to_respawn; bool squad_wiped; }`
    - `on_peer_disconnected(peer_id, remaining_active_squad_ids)` → повертає `bool squad_wiped`
    - `reset()` / `clear_for_level_transition()`
  - Інваріант Squad Wipe: якщо `active_squad_ids.size() >= 2` і кількість гравців у стані `alive` падає до `0` (усі перебувають у `downed` або `respawning`), виставляється `squad_wiped = true`, подальші респавни зупиняються.

### 3.2. Прапори стану в `src/xrGame/xrRazom/player/xrr_player_wire.h`
- Використати наявний `xrr_mstate_wounded = (1u << 31)` для стану `downed`.
- Додати `xrr_mstate_respawning = (1u << 29)` для стану `respawning`.

### 3.3. Постійні дані світу (`squad_camp` та `last_level_entry`)
- Структури на хості:
  - `SquadCampState { bool active; std::string level_name; u16 campfire_id; u32 lvid; u32 gvid; Vec3 pos; float yaw; std::uint64_t set_by; }`
  - `LevelEntryPoint { bool valid; std::string level_name; u32 lvid; u32 gvid; Vec3 pos; float yaw; }`
- Збереження між сейвами й переходами:
  - Додати ключі `"xrr_squad_camp"` та `"xrr_last_level_entry"` у `WORLD_KEYS` у `gamedata/scripts/xrr_world_mdata.script`.
  - Після завантаження сейву хост зчитує їх із `alife_storage_manager.get_state()` у C++ (`load_host_camp_and_entry_from_mdata()`); при кожному оновленні записує назад у `alife_storage_manager.get_state()`.
  - При `CLIENT_READY` хост відправляє новому/перепідключеному піру актуальний `camp_sync` (якщо `squad_camp.active == true`), а також поточні `wounded_player_ids` і `respawning_player_ids` (з залишком `respawn_ms`).

---

## 4. Детальний план змін по підсистемах

### Етап 1. Контракт, кодеки та арбітр (чистий C++23, без залежностей рушія)
- **Файли**:
  - `CMakeLists.txt` — підняти `XRAY_XRRAZOM_BUILD_TAG` до `"-mvk.30"`.
  - `src/xrGame/xrRazom/player/xrr_player_combat.h` — розширити `WoundedSub`, `WoundedStateEvent` (додати `respawn_ms`, `dest_kind`, `campfire_id`, `level_name`, `gvid`, `lvid`, `pos`, `yaw`, кодувати умовно за `sub`, щоб зберегти компактність пакетів), реалізувати `SquadLifeArbiter`.
  - `src/xrGame/xrRazom/player/xrr_player_wire.h` — додати `xrr_mstate_respawning`.
  - `src/xrGame/xrRazom/net/xrr_lan_session.cpp` — оновити фільтр вхідних `WOUNDED_STATE` на хості (заборонити host-only підтипи від клієнтів; дозволити `finish_off` і `camp_set_request` від пірів).
- **Тести етапу 1**:
  - Розширити `tests/xrr_player_wire_contract.cpp`: round-trip і відмова на биті пакети для всіх нових `WoundedSub`; юніт-тести `SquadLifeArbiter` (один рятівник на двох, таймаут 30 с → `respawn_wait` → 30 с → `ready_to_respawn`, добивання `downed → respawning`, Squad Wipe при 0 живих, Squad Wipe при disconnect останнього живого, reset при переході рівня).
  - Розширити `tests/xrr_lan_session_smoke.cpp`: перевірка доставки `camp_set_request` → `camp_sync`, `finish_off` → `respawn_wait` → `respawn_execute`, `squad_wipe`, та відхилення спуфінгу host-only підтипів гостем.
  - Оновити очікуваний тег у `tests/xrr_handshake_contract.cpp` (`-mvk.30`).

### Етап 2. Універсальне перехоплення будь-якої смерті та блокування керування
- **Файли**:
  - `src/xrGame/xrRazom/bridge/xrr_bridge_player.h` — замінити `on_local_actor_hit_clamp` на чистий набір хуків:
    - `bool on_local_actor_condition_clamp(float curr_health, float& in_out_delta_health, float& in_out_delta_rad, float& in_out_delta_psy);`
    - `bool intercept_local_actor_kill(std::uint16_t who_id);`
    - `bool is_local_actor_downed();`
    - `bool is_local_actor_respawning();`
    - `bool is_local_actor_incapacitated();` (`downed || respawning`)
    - `void on_set_camp_key_pressed();`
  - `src/xrGame/Actor.cpp` — прибрати старий pre-armor виклик `xrr::on_local_actor_hit_clamp` із `CActor::Hit()`; залишити `xrr::on_local_actor_death()` у `CActor::Die()`.
  - `src/xrGame/EntityCondition.cpp` (`CEntityCondition::UpdateCondition`) — для `m_object == Actor()`:
    - При `respawning` або активному `respawn_grace_until`: обнулити негативні `m_fDeltaHealth`, `m_fDeltaRadiation`, `m_fDeltaPsyHealth`, не дати здоров'ю впасти.
    - При `alive`: якщо `curr_health + m_fDeltaHealth <= 0.f` і кооп-респавн активний (`connected` + ≥1 `saw_peer_live` інший гравець) → затиснути здоров'я на `0.10f`, обнулити `m_fDeltaHealth` і викликати `enter_local_downed()`.
    - При `downed`: заморозити пасивний DoT (щоб кровотеча/радіація не вбили миттєво); якщо прийшов бойовий хіт, масштабувати (`* 0.12f`), і при `curr_health + m_fDeltaHealth <= 0.f` затиснути на `0.10f` і викликати `request_local_finish_off()` (перехід у `respawning`, не в `Die()`).
  - `src/xrGame/Entity.cpp` (`CEntity::KillEntity`) — для `this == Actor()`:
    - Якщо `xrr::intercept_local_actor_kill(whoID)` повертає `true` (кооп активний і НЕ `local_squad_wipe_fatal`): повернути `SetfHealth(0.10f)`, перевести `alive → downed` або `downed → respawning` (якщо вже `respawning` — проігнорувати) і виконати ранній `return;` до `ACTOR_BEFORE_DEATH_CALLBACK` і `GE_DIE`.
  - `src/xrGame/xrRazom/xrr_engine_session.cpp` (`PEER_ACTOR_HIT`) — наносити дружній вогонь через `actor->conditions().ChangeHealth(-hit.damage)` замість прямого `SetfHealth(0.f)`, щоб він теж проходив через `UpdateCondition()`.
  - `src/xrGame/ActorInput.cpp` (`IR_OnKeyboardPress`, `IR_OnKeyboardHold`, `IR_OnMouseWheel`, `IR_OnMouseMove`) та `src/xrGame/Actor_Movement.cpp` (`g_cl_CheckControls`):
    - Коли `xrr::is_local_actor_incapacitated()`: блокувати рух (`mstate_wishful &= ~(mcAnyMove | mcJump | mcSprint)`), стрільбу, кидки, слоти, інвентар, взаємодію. У `downed` залишити огляд мишею (з примусовим `mcCrouch | mcLowCrouch` для зниженої камери); у `respawning` блокувати і рух камери.
    - При вході в `downed`: сховати діалоги (`CurrentGameUI()->HideShownDialogs()`), прибрати активну зброю (`inventory().Activate(NO_ACTIVE_SLOT)`), висадити з транспорту (`use_HolderEx(nullptr, true)`).
  - `src/xrGame/GraviZone.cpp` та `src/xrGame/Mincer.cpp` (`AffectPullAlife`): якщо `EA == Actor() && xrr::is_local_actor_incapacitated()`, одразу `return;` і деактивувати телекінез.
  - `src/xrGame/xrRazom/player/xrr_player_engine.cpp` та `xrr_peer_avatar.cpp`:
    - У `sample_local_player_state()` виставляти `xrr_mstate_wounded` при `downed` і `xrr_mstate_respawning` при `respawning`.
    - У `CXrrPeerAvatar::apply_player_state()` при `xrr_mstate_wounded` тримати аватар у пригнутій позі (`mcCrouch | mcLowCrouch`) без зброї; при вході піра в `respawning` — викликати `apply_peer_avatar_death(avatar_id)` (візуальний труп на місці падіння протягом 30 с), а при `respawn_execute` — `despawn_peer_avatar(old_id)` і `spawn_peer_avatar(...)` у точці відродження (чистий живий аватар без зламаної ragdoll-фізики!).

### Етап 3. Політика інвентарю («тільки пістолет») і відновлення 100% здоров'я
- **Файли**:
  - `src/xrGame/xrRazom/player/xrr_peer_db_engine.h/.cpp` та `src/xrGame/xrRazom/xrr_engine_session.cpp`:
    - Реалізувати `strip_local_inventory_to_pistol()`:
      1. Визначити предикат `is_pistol_item(const CInventoryItem& item)`: перевіряє LTX `kind == "w_pistol"`, fallback `smart_cast<const CWeaponPistol*>(&item) != nullptr` або (`slot == 1 && animation_slot == 1`).
      2. Обрати єдиний пістолет, що зберігається: пріоритет — слот `INV_SLOT_2`, інакше перший пістолет у слоті `INV_SLOT_3` або рюкзаку `m_ruck`.
      3. Зберегти:
         - обраний пістолет (із поточними набоями в магазині та апгрейдами);
         - системний `bolt` (`BOLT_SLOT`, критично для рушія та проходження аномалій, аналогічно до `is_bolt_section` у `xrr_peer_db_engine.cpp`);
         - *(захист сюжету/навігації — винести в легко змінювані bool-константи `keep_pda_on_respawn = true`, `keep_quest_items_on_respawn = true`, `grant_fallback_pm_if_no_pistol = true`)*: КПК у `PDA_SLOT` (щоб працювала мапа з міткою табору/напарників), предмети з `quest_item = true` (щоб не ламати спільні завдання), і якщо в інвентарі взагалі не було пістолета — видати базовий `wpn_pm` (через leased ID на гості або `alife->spawn_item` на хості).
      4. Усі інші предмети (основна зброя, костюм, шолом, рюкзак, артефакти на поясі, гранати, аптечки, їжа, набої, детектор, ліхтар, ніж тощо) вилучити через `destroy_server_and_client_entity(id)` (коректно чистить серверний і клієнтський реєстр без завислих ID).
      5. Очистити `ACTOR_DEFS::g_quick_use_slots` (для втрачених секцій), повернути базовий візуал актора без костюма, перемістити збережений пістолет у `INV_SLOT_2` та активувати його.
      6. Примусово надіслати `PLAYER_EQUIPPED`, а на гості — `PLAYER_INVENTORY` + `PEER_PROGRESS`, щоб `host_peer_db` одразу зберіг оновлений інвентар.
    - Реалізувати `restore_local_actor_for_respawn(const Vec3& pos, float yaw)`:
      - `actor->SetfHealth(1.0f)`, `conditions().ClearWounds()`, `SetRadiation(0.f)`, `SetPsyHealth(1.0f)`, `SetPower(1.0f)`, `SetMaxPower(1.0f)`, `SetSatiety(std::max(GetSatiety(), 0.7f))`, очистити активні бустери (`RestorePeerBoosters({})`).
      - `actor->MoveActor(Fvector().set(pos.x, pos.y, pos.z), Fvector().set(0.f, yaw, 0.f))`.
      - Виставити `respawn_grace_until = Device.dwTimeGlobal + respawn_grace_ms`.
      - Викликати Lua-колбек `xrr_world_sync.on_local_respawn()` (знімає `black.ppe`, скидає `actor_status_thirst` / `actor_status_sleep`, показує коротке повідомлення про відродження).
    - **Захист від реконект-абузу**: якщо гість від'єднався в стані `respawning` (уже помер, але 30 с ще не минули), хост одразу очищає `rec->items` у `host_peer_db` за тим самим правилом (лишає тільки пістолет + базові винятки), виставляє `rec->health = 1.0f` і записує координати точки респавну в `rec->pos/lvid/gvid/yaw`, щоб при перепідключенні він з'явився вже на таборі/вході тільки з пістолетом.

### Етап 4. Табір біля багаття (`CZoneCampfire`) та точка останнього входу на локацію
- **Файли**:
  - `src/xrGame/xr_level_controller.h/.cpp` та `src/xrGame/Level_input.cpp` — додати дію `kXRR_SET_CAMP` (`"xrr_set_camp"`, дефолтна клавіша `H`, ігнорувати при `CUICustomEdit::IsAnyInputFocused()`).
  - `gamedata/scripts/modxml_xrr_options.script` — інжектнути `<command id="kb_xrr_set_camp" exe="xrr_set_camp"/>` у `ui\ui_keybinding.xml`.
  - `src/xrGame/xrRazom/xrr_engine_session.cpp`:
    - `find_nearest_campfire(float max_dist = 3.0f)` — сканує `Level().Objects` на `CZoneCampfire*` із `is_leasable_id(id)`.
    - `find_safe_campfire_respawn_pos(const CZoneCampfire& fire, u32& out_lvid, u16& out_gvid, float& out_yaw)` — шукає вільну AI-ноду `level_graph` по колу (12 секторів, радіус `std::max(2.2f, fire.Radius() + 0.9f)`), перевіряє `check_vertex_in_direction`, уникає перетину з гравцями й аномаліями, повертає погляд `yaw` у бік багаття.
    - `find_safe_entry_respawn_pos(const LevelEntryPoint& entry, u32& out_lvid, float& out_yaw)` — бере `entry.pos`; якщо там стоїть інший гравець, зміщує через `level_graph`, додатково перевіряючи відсутність перетину з будь-яким `CLevelChanger` у `Level().Objects` (щоб не викинути гравця одразу в діалог переходу на попередню локацію).
    - `resolve_host_respawn_target(std::uint64_t player_id)` — авторитетний вибір:
      1. `squad_camp.active && squad_camp.level_name == current_level` → безпечна точка біля `squad_camp` (якщо багаття онлайн — перерахувати вільну точку навколо нього, інакше використати збережені `squad_camp.pos/lvid/gvid`).
      2. Інакше `last_level_entry.valid && last_level_entry.level_name == current_level` → `find_safe_entry_respawn_pos(last_level_entry)`.
      3. Інакше → fallback (початкова позиція хоста на рівні).
    - У `on_host_change_level(dest_gvid, dest_lvid, dest_pos, dest_yaw)` — оновлювати `host_last_level_entry` і синхронізувати в `world m_data`.
    - При першому `local_actor_ready()` на хості, якщо `host_last_level_entry.level_name != current_level` — ініціалізувати `host_last_level_entry` поточною позицією актора хоста (покриває New Game і старі сейви).
    - У `on_level_unload()` та при `SESSION_RESET` — викликати `reset_level_life_state()` (очистити `local_life_state`, таймери, `wounded_player_ids`, `respawning_player_ids`, `host_rescue_arbiter`, `local_squad_wipe_fatal`), зберігши `squad_camp` і `last_level_entry`.
    - Експорт у Lua (`xrrazom_lan`):
      - `nearest_campfire(radius)`
      - `set_squad_camp(campfire_id)`
      - `squad_camp()`
      - розширення `wounded_status()` полями: `life_state` (`"alive"|"downed"|"respawning"|"wiped"`), `respawn_ms`, `respawn_dest` (`"camp"|"level_entry"|"fallback"`), `camp_key_name`
      - розширення записів `remote_players()` полями: `respawning`, `respawn_ms`
  - `gamedata/scripts/xrr_world_mdata.script` — додати `"xrr_squad_camp"` і `"xrr_last_level_entry"` у `WORLD_KEYS` + helper-и `get_squad_camp`/`set_squad_camp`, `get_last_level_entry`/`set_last_level_entry`.

### Етап 5. HUD, КПК-маркер табору та локалізація (UKR / ENG)
- **Файли**:
  - `gamedata/configs/ui/ui_xrr_lan_hud.xml` — додати `camp_panel` (підказка біля багаття) та оверлей/текст очікування відродження (`respawn_panel` або розширення `wounded_panel`).
  - `gamedata/configs/ui/map_spots_xrr.xml` — додати `xrr_camp_location` (`xrr_camp_spot` / `xrr_camp_mini_spot` на ванільній іконці багаття/табору для паритету R4/R5).
  - `gamedata/scripts/xrr_lan_hud.script`:
    - `UpdateCampHint()`: показувати підказку біля багаття (`Натисніть [H], щоб встановити табір скваду` або `Табір скваду встановлено тут`), коли гравець живий і не в діалозі/меню.
    - `SyncCampSpot()`: тримати мітку `xrr_camp_location` на `campfire_id` на КПК, якщо табір на поточній локації (і знімати стару при перенесенні табору).
    - `UpdateWounded()` / `UpdateRespawn()`:
      - при `downed`: таймер порятунку (30 с);
      - при `respawning`: затемнення екрана + таймер `Ви загинули. Відродження біля табору / на вході локації через %d с`;
      - при `wiped`: повідомлення `Увесь сквад загинув. Завантажте останнє збереження`;
      - у `UpdateParty()`: для напарника в `respawning` показувати `ЗАГИНУВ (%d с)`.
  - `gamedata/scripts/xrr_world_sync.script`:
    - `on_local_respawn_wait(ms, dest_kind)` — увімкнути `black.ppe` (`level.add_pp_effector("black.ppe", 106, true)`).
    - `on_local_respawn()` — прибрати `black.ppe` (`level.remove_pp_effector(106)`), скинути спрагу/сон, надіслати коротке сповіщення.
    - `on_squad_wipe()` — прибрати `black.ppe`, показати повідомлення про загибель скваду.
    - `on_squad_camp_updated(nick, level_name)` — сповіщення в чат/новини про новий табір.
  - `gamedata/configs/text/ukr/ui_xrr_lan.xml` та `gamedata/configs/text/eng/ui_xrr_lan.xml` — додати симетричний набір ключів (100% паритет UKR/ENG):
    - `kb_xrr_set_camp`
    - `st_xrr_camp_set_hint`, `st_xrr_camp_active_hint`, `st_xrr_camp_spot_hint`, `st_xrr_camp_set_news`
    - `st_xrr_respawn_camp_hint`, `st_xrr_respawn_entry_hint`, `st_xrr_respawn_fallback_hint`, `st_xrr_respawn_done`
    - `st_xrr_squad_wipe_hint`, `ui_xrr_hud_respawning_fmt`

---

## 5. План верифікації

### Автоматичні перевірки (Linux + Windows cross-compile)
1. **Збірка з `XRAY_ENABLE_XRRAZOM=ON` та solo-збірка `XRAY_ENABLE_XRRAZOM=OFF`** (перевірка відсутності помилок компіляції в обох конфігураціях).
2. **Контрактні C++ тести**:
   - `ctest --preset linux-x64-pal-release -R "^xrr_" --output-on-failure` (зокрема оновлені `xrr_player_wire_contract`, `xrr_lan_session_smoke`, `xrr_handshake_contract`).
   - Перевірка Windows MinGW збірки (`cmake --build --preset windows-x64-cross-release`).
3. **Lua та XML перевірки**:
   - `luac -p` для всіх змінених `gamedata/scripts/*.script`.
   - `lua tests/xrr_world_sync_contract.lua gamedata/scripts`.
   - Валідація XML і 100% симетрії ключів між `ukr/ui_xrr_lan.xml` та `eng/ui_xrr_lan.xml`.

### Живий мережевий прогін (2 клієнти: Хост + Гість)
1. **Табір на поточній локації**:
   - Гість підходить до багаття на Кордоні, бачить підказку, натискає `H` → табір синхронізується, на КПК обох гравців з'являється мітка табору.
   - Гість гине від: (а) куль, (б) кровотечі/радіації, (в) аномалії → щоразу проходить 30 с `downed` (знерухомлений, не може стріляти/лікуватись) → 30 с `respawning` (чорний екран, таймер) → відроджується поруч із багаттям (не у вогні!) зі 100% HP і тільки з пістолетом; на хості аватар живий у новій точці без ragdoll-артефактів.
2. **Табір на іншій локації**:
   - Сквад переходить на Звалище (табір лишається на Кордоні).
   - Хост або гість помирає (не підняли) → через 30 с + 30 с відроджується в точці входу на Звалище (поза тригером зворотного переходу на Кордон) зі 100% HP і тільки з пістолетом.
3. **Успішний порятунок**:
   - Напарник встигає підняти пораненого аптечкою (`F` 2.5 с) → спорядження зберігається, кровотеча зупинена, таймер скасовується.
4. **Squad Wipe**:
   - Обидва гравці падають одночасно (наприклад, один у `respawning`, другий падає в `downed` або обидва в `downed`) → миттєвий `squad_wipe`, на обох клієнтах спрацьовує `game_over`, завантаження збереження хостом чисто перезапускає сесію зі збереженим табором і точкою входу.
5. **Перехід локації та реконект під час поранення/респавну**:
   - Перехід локації чисто скидає `downed`/`respawning` стани без залипання HUD/блокування вводу.
   - Реконект гостя під час `respawning` не повертає втрачене спорядження.

---

## 6. Ризики та нюанси, на які звернути увагу при імплементації

- **Ніколи не викликати `CActor::Die()` для одиночної смерті в коопі**: після `AlreadyDie() == true` локальний `CActor` переходить у незворотний ragdoll/death-стан; реальна смерть дозволяється **лише** при `squad_wipe` або у соло-грі.
- **Системні предмети при зачистці до пістолета**: обов'язково зберігати `bolt` (`BOLT_SLOT`); рекомендовано також зберігати КПК (`PDA_SLOT`) та `quest_item = true` (щоб не заблокувати мапу з табором і спільні квести). За відсутності пістолета в інвентарі — видавати базовий `wpn_pm` (або залишати порожні руки, якщо обрано хардкорний варіант).
- **Зворотний `CLevelChanger` на точці входу**: перевіряти дистанцію від найближчих `CLevelChanger`, щоб офсет респавну не закинув гравця у тригер переходу назад.
- **Аномалії та вогонь багаття**: зміщувати точку відродження на `max(2.2 м, fire.Radius() + 0.9 м)` на валідну AI-ноду `level_graph`, щоб гравець не загорявся відразу після спавну.
- **Синхронізація ID предметів на гості**: знищення речей на гості має звільняти/синхронізувати стан через `PLAYER_INVENTORY`, а видача fallback-пістолета (якщо увімкнена) — брати ID з `peer_leases`.

//! Keep both translations and their format arguments together. The UI and
//! the background worker set the locale independently (including in tests).
use serde::{Deserialize, Serialize};
use std::cell::Cell;

#[derive(Clone, Copy, Default, PartialEq, Debug, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Language {
    #[default]
    Uk,
    En,
}

thread_local! {
    static CURRENT: Cell<Language> = const { Cell::new(Language::Uk) };
}

impl Language {
    pub fn current() -> Self {
        CURRENT.get()
    }

    pub fn activate(self) {
        CURRENT.set(self);
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Uk => "Українська",
            Self::En => "English",
        }
    }
}

macro_rules! messages {
    ($($name:ident => $uk:literal, $en:literal;)*) => {$(
        pub fn $name() -> &'static str {
            match CURRENT.get() {
                Language::Uk => $uk,
                Language::En => $en,
            }
        }
    )*};
}

macro_rules! formatted {
    ($($name:ident($($arg:ident),+) => $uk:literal, $en:literal;)*) => {$(
        pub fn $name($($arg: impl std::fmt::Display),+) -> String {
            match CURRENT.get() {
                Language::Uk => format!($uk, $($arg=$arg),+),
                Language::En => format!($en, $($arg=$arg),+),
            }
        }
    )*};
}

messages! {
    pick_anomaly => "Виберіть папку Anomaly", "Select the Anomaly folder";
    preparing => "Підготовка гри…", "Preparing game…";
    importing => "Імпорт мода…", "Importing mod…";
    refreshed => "Список модів оновлено", "Mod list refreshed";
    interrupted => "Фонова операція перервана", "Background operation interrupted";
    one_mod => "Перетягуйте по одному моду за раз.", "Drop one mod at a time.";
    locate => "Де встановлена Anomaly?", "Where is Anomaly installed?";
    folder_tip => "Виберіть папку з fsgame.ltx та каталогом bin.", "Select the folder containing fsgame.ltx and the bin directory.";
    choose_game => "Вибрати папку гри", "Select game folder";
    keep_open => "Лаунчер має залишатися відкритим до завершення.", "Keep the launcher open until this finishes.";
    minimize => "Згорнути", "Minimize";
    error => "Помилка", "Error";
    close => "Закрити", "Close";
    settings => "Налаштування", "Settings";
    delete_profile => "Видалити профіль", "Delete profile";
    duplicate => "Створити копію профілю", "Duplicate profile";
    profile => "Профіль", "Profile";
    choose_renderer => "Виберіть доступний рендерер", "Select an available renderer";
    play => "▶   Грати", "▶   Play";
    change_folder => "Змінити папку", "Change folder";
    new_profile => "Новий профіль", "New profile";
    duplicate_tip => "Буде скопійовано налаштування, вибір модів та їх порядок. Збереження гри спільні.", "Copies your settings, enabled mods and load order. All profiles share saved games.";
    profile_name => "Назва профілю", "Profile name";
    create => "Створити", "Create";
    delete_question => "Видалити профіль?", "Delete profile?";
    delete => "Видалити", "Delete";
    remove_question => "Прибрати мод з усіх профілів?", "Remove this mod from all profiles?";
    remove => "Прибрати", "Remove";
    cancel => "Скасувати", "Cancel";
    zip => "+  Імпорт ZIP", "+  Import ZIP";
    folder => "+  З папки", "+  From folder";
    mod_folder => "Мод із gamedata", "Mod containing gamedata";
    refresh => "Оновити", "Refresh";
    find_mod => "Пошук модів", "Search mods";
    no_mods => "Бібліотека модів порожня", "Mod library is empty";
    drop_mod => "Перетягніть сюди ZIP або папку з gamedata. Нові моди вимкнені.", "Drop a ZIP or folder containing gamedata here. New mods start disabled.";
    priority => "Нижчий рядок має вищий пріоритет. Стрілки змінюють порядок у повному списку.", "Lower rows have higher priority. The arrows reorder the full list.";
    no_results => "Модів за цим запитом не знайдено.", "No matching mods.";
    remove_mod => "Прибрати мод", "Remove mod";
    increase => "Підвищити пріоритет", "Increase priority";
    decrease => "Знизити пріоритет", "Decrease priority";
    missing => "Відсутній", "Missing";
    check_error => "Не вдалося перевірити конфлікти", "Could not check for conflicts";
    no_conflicts => "Конфліктів не виявлено", "No conflicts detected";
    no_conflicts_tip => "Перевірено шляхи активних модів. Сумісність скриптів під час гри не перевіряється.", "Checked enabled mod paths. Script behaviour at runtime is not tested.";
    checking => "Перевіряю файли модів і базової гри…", "Checking mods and base game files…";
    all_files => "Усі", "All";
    between_mods => "Між модами", "Mod overlaps";
    base => "Базова гра", "Base game";
    override_tip => "Заміна файлу може бути навмисною. Праворуч показано мод із вищим пріоритетом.", "Overrides can be intentional. The mod on the right takes priority.";
    vk_tip => "R5 перевіряє сумісність DDS. Для шейдерів показано попередження за шляхом файлу.", "Checks DDS compatibility with R5 and flags shader paths that may need review.";
    legacy_shader => "Шейдер DirectX. R5 не застосовує цю заміну. Перевірте наявність версії для Vulkan.", "DirectX shader. R5 ignores this override. Check for a Vulkan version.";
    loose_shader => "R5 не підхоплює код шейдерів із цієї папки автоматично. Перевірте вимоги мода.", "R5 does not automatically load shader code here. Check the mod's requirements.";
    materials => "Зміна бібліотеки матеріалів shaders.xr може вплинути на R5. Перевірте матеріали в грі.", "The shaders.xr material library affects R5. Check the materials in-game.";
    dds_header => "R5 не прочитає заголовок DDS. Перевірте або замініть файл.", "R5 cannot read the DDS header. Verify or replace this file.";
    dds_size => "Розмір DDS перевищує ліміт R5 у 256 МіБ.", "DDS exceeds the R5 limit of 256 MiB.";
    dds_shape => "R5 не підтримує таку форму текстури, кількість шарів або структуру кубічної карти.", "R5 does not support this texture shape, layer count or cubemap layout.";
    dds_dims => "Ширина й висота DDS для R5 мають бути в межах 1–16 384 пікселів.", "DDS width and height must each be 1–16,384 pixels for R5.";
    dds_format => "R5 не підтримує цей формат пікселів DDS. Експортуйте текстуру у сумісному форматі.", "Unsupported DDS pixel format for R5. Re-export in a supported format.";
    dds_truncated => "У DDS бракує даних для всіх заявлених рівнів деталізації. Замініть файл.", "DDS data is too short for the declared mip levels. Replace the file.";
    dds_unreadable => "Не вдалося прочитати DDS. Перевірте доступ до файлу й оновіть список.", "Could not read the DDS. Check file access and refresh.";
    vk_question => "Перевірити моди перед запуском?", "Review mods before launching?";
    review => "Переглянути", "Review";
    play_anyway => "Усе одно грати", "Play anyway";
    partial => "Перевірка неповна", "Partial scan";
    find_conflict => "Пошук файлів або модів", "Search files or mods";
    no_matches => "Збігів не знайдено.", "No matches found.";
    display => "Екран", "Display";
    launch_options => "Параметри запуску", "Launch options";
    renderer => "Рендерер", "Renderer";
    screen_mode => "Режим екрана", "Display mode";
    resolution => "Роздільна здатність", "Resolution";
    fps => "Ліміт FPS", "FPS limit";
    unlimited => "0 вимикає ліміт", "0 for unlimited";
    vsync => "Вертикальна синхронізація", "Vertical sync";
    render_thread => "Потік рендерингу R5", "R5 render thread";
    hud => "Моніторинг R5", "R5 performance HUD";
    compact => "Компактний", "Compact";
    extended => "Розширений", "Extended";
    disabled => "Вимкнено", "Off";
    prefetch => "Попереднє завантаження звуків", "Preload sounds";
    debug => "Режим налагодження", "Debug mode";
    autosave => "Зміни зберігаються в профілі автоматично й застосовуються під час запуску гри.", "Changes are saved to your profile automatically and applied when you start the game.";
    borderless => "Без рамки", "Borderless";
    fullscreen => "На весь екран", "Fullscreen";
    windowed => "У вікні", "Windowed";
    bad_resolution => "Некоректна роздільна здатність", "Invalid resolution";
    bad_hud => "Некоректний ліміт FPS або режим HUD", "Invalid FPS limit or HUD mode";
    custom_flags => "Приберіть власні -ltx та -fsltx з commandline.txt", "Remove custom -ltx and -fsltx flags from commandline.txt";
    quote => "Незакриті лапки у commandline.txt", "Unclosed quote in commandline.txt";
    too_long => "Завеликий commandline.txt для буфера рушія", "commandline.txt is too long for the engine buffer";
    engine_missing => "Не знайдено вибраний рушій у bin/", "The selected engine was not found in bin/";
    name_limits => "Введіть назву до 40 символів", "Enter a name of up to 40 characters";
    profile_exists => "Такий профіль уже є", "A profile with this name already exists";
    bad_root => "Виберіть папку з fsgame.ltx та bin/ для цієї платформи", "Choose a folder with fsgame.ltx and the bin/ directory for this platform";
    locked => "Цю гру вже відкрито в іншому лаунчері", "Another launcher already has this game open";
    profile_error => "Помилка читання monolith/profiles.json", "Could not read monolith/profiles.json";
    bad_index => "Хибний номер профілю у profiles.json", "Invalid profile number in profiles.json";
    bad_filename => "Назва файлу не в UTF-8", "File name is not UTF-8";
    bad_mod_name => "Назва мода не в UTF-8", "Mod name is not UTF-8";
    zip_error => "Не вдалося прочитати ZIP", "Could not read the ZIP archive";
    zip_count => "Забагато файлів у ZIP", "Too many files in the ZIP archive";
    zip_path => "Небезпечний шлях у ZIP", "Unsafe path in the ZIP archive";
    zip_limit => "Обсяг ZIP після розпакування перевищує 16 ГіБ", "The extracted ZIP exceeds 16 GiB";
    multiple => "Кілька папок gamedata. Виберіть одну з них окремо.", "Multiple gamedata folders found. Choose one individually.";
    missing_data => "Не знайдено папку gamedata у вибраному моді", "No gamedata folder found in this mod";
    separate => "Виберіть окрему папку мода", "Select a separate mod folder";
    formats => "Підтримуються ZIP або папка з gamedata", "Choose a ZIP archive or folder containing gamedata";
    unknown_name => "Невідома назва мода", "Unknown mod name";
    empty_data => "Порожня папка gamedata", "Empty gamedata folder";
    incomplete => "Неповний шлях у fsgame.ltx", "Incomplete path in fsgame.ltx";
    standard => "Потрібна стандартна папка gamedata", "The standard gamedata folder is required";
    relative => "У fsgame.ltx потрібні відносні шляхи", "Use relative paths in fsgame.ltx";
    after_game => "Вкажіть папку після --game", "Specify a folder after --game";
    specify_game => "Вкажіть папку гри через --game", "Specify the game folder using --game";
    default_profile => "Основний", "Default";
    language => "Мова", "Language";
    theme => "Тема", "Theme";
    dark => "Темна", "Dark";
    light => "Світла", "Light";
    system => "Системна", "System";
    shortcut => "Створити ярлик", "Create shortcut";
    shortcut_tip => "Додати ярлик лаунчера на стільницю", "Add the launcher to your desktop";
    shortcut_done => "Ярлик на стільниці створено", "Desktop shortcut created";
    shortcut_error => "Не вдалося створити ярлик на стільниці", "Could not create the desktop shortcut";
    preferences_error => "Не вдалося прочитати налаштування лаунчера", "Could not read launcher preferences";
    preferences_save => "Не вдалося зберегти налаштування лаунчера", "Could not save launcher preferences";
    usage => "monolith-launcher [--game <папка гри>] [--play або --shortcut]", "monolith-launcher [--game <game folder>] [--play or --shortcut]";
}

formatted! {
    mods(count) => "Моди   {count}", "Mods   {count}";
    conflicts(count) => "Конфлікти   {count}", "Conflicts   {count}";
    vk_status(count) => "Попередження Vulkan R5    {count}   ·   Відкрийте «Конфлікти»", "Vulkan R5 warnings    {count}   ·   See Conflicts";
    vk_prompt(count) => "Файлів із попередженнями для Vulkan R5 — {count}. Деякі текстури або ефекти можуть не відображатися.", "Vulkan R5 flagged {count} files. Some textures or effects may not appear.";
    skipped(count) => "Не вдалося перевірити частину архівів ({count}). Наведіть для подробиць.", "Some archives could not be checked ({count}). Hover for details.";
    file_as_folder(name,parent,path) => "Мод «{name}» створює конфлікт. «{parent}» є файлом, але для «{path}» потрібна папка. Вимкніть мод або виправте шлях.", "Mod “{name}” causes a conflict. “{parent}” is a file but “{path}” requires it to be a folder. Disable the mod or fix the path.";
    added(name) => "Додано «{name}». Увімкніть мод у списку.", "Added “{name}”. Enable it in the mod list.";
    summary(active,total,files) => "Активні моди   {active} / {total}     ·     Файли модів   {files}", "Active mods   {active} / {total}     ·     Mod files   {files}";
    delete_tip(name) => "Профіль «{name}» буде видалено. Моди та збереження гри залишаться.", "Delete “{name}”? Mods and saved games will be kept.";
    remove_tip(name) => "«{name}» буде переміщено до monolith/trash, якщо він ще є на диску.", "“{name}” will move to monolith/trash if it is still on disk.";
    files(count) => "Файлів   {count}", "Files   {count}";
    read(path) => "Читання {path}", "Reading {path}";
    write(path) => "Запис {path}", "Writing {path}";
    start(path) => "Запуск {path}", "Launching {path}";
    missing_mod(name) => "Мод «{name}» відсутній. Вимкніть або поверніть його.", "Mod “{name}” is missing. Disable or restore it.";
    invalid(name) => "Неприпустиме ім’я файлу «{name}»", "Invalid file name “{name}”";
    link(path) => "Посилання або спеціальний файл: {path}", "Link or special file: {path}";
    case_duplicate(key) => "Дублікати файлу з різним регістром: {key}", "Duplicate files differing only by case: {key}";
    check(path) => "Перевірте {path}", "Check {path}";
    empty_mod(name) => "Порожній мод «{name}»", "Empty mod “{name}”";
    zip_write(name) => "Дублікат або помилка запису: {name}", "Duplicate or write error: {name}";
    zip_size(name) => "Хибний розмір у ZIP: {name}", "Incorrect size in ZIP: {name}";
    installed(name) => "Мод «{name}» уже встановлено", "Mod “{name}” is already installed";
    copy(path) => "Копіювання {path}", "Copying {path}";
    fs_alias(required) => "Нестандартне визначення {required} у fsgame.ltx", "Unsupported definition of {required} in fsgame.ltx";
}

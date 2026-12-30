use crate::{game, mods, store::Installation};
use anyhow::Result;
use std::fs;
use std::io::Write;
use std::path::Path;
use tempfile::TempDir;
use zip::{ZipWriter, write::SimpleFileOptions};

fn write(root: &Path, path: &str, data: impl AsRef<[u8]>) {
    let path = root.join(path);
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, data).unwrap();
}

pub(crate) fn fixture() -> TempDir {
    let root = tempfile::Builder::new()
        .prefix("test game ")
        .tempdir()
        .unwrap();
    let dir = root.path();
    write(
        dir,
        "fsgame.ltx",
        concat!(
            "; sample\r\n",
            "$app_data_root$ = true|false|$fs_root$|appdata\\\r\n",
            "$arch_dir$ = false|false|$fs_root$|db\\\r\n",
            "$arch_dir_maps$ = false|false|$arch_dir$|levels\\\r\n",
            "$game_data$ = true|true|$fs_root$|gamedata\\\r\n"
        ),
    );
    write(dir, "gamedata/Scripts/Actors.script", "base");
    write(dir, "gamedata/textures/only.dds", "original");
    write(
        dir,
        "appdata/user.ltx",
        b"vid_mode 1920x1080\r\ncustom \xff\x82\r\nvid_mode 1366x768\r\nrs_screenmode windowed\r\n",
    );
    write(
        dir,
        "commandline.txt",
        "-r4 -smap2048 -dbg -other \"one  two\"\n",
    );
    write(dir, "bin/xrEngine", "");
    write(dir, "bin/AnomalyVK.exe", "");
    root
}

fn zip_file(path: &Path, entries: &[&str]) -> Result<()> {
    let mut zip = ZipWriter::new(fs::File::create(path)?);
    for entry in entries {
        zip.start_file(*entry, SimpleFileOptions::default())?;
        zip.write_all(b"second")?;
    }
    zip.finish()?;
    Ok(())
}

#[test]
fn import_order_conflicts_and_isolation() -> Result<()> {
    let root = fixture();
    let dir = root.path();
    let mut game = Installation::open(dir)?;
    let source = tempfile::tempdir()?;
    write(
        source.path(),
        "Перший/gamedata/scripts/actors.script",
        "first",
    );
    let zip = source.path().join("Second.zip");
    zip_file(
        &zip,
        &[
            "readme.txt",
            "wrapper/GameData/SCRIPTS/actors.script",
            "wrapper/GameData/configs/mod.ltx",
        ],
    )?;
    let first = source.path().join("Перший/gamedata");
    assert_eq!(mods::import(dir, &first)?, "Перший");
    assert_eq!(mods::import(dir, &zip)?, "Second");
    assert!(mods::import(dir, &zip).is_err());
    game.refresh()?;
    let order = &mut game.state.current_mut().mods;
    assert_eq!(order.len(), 2);
    assert!(mods::prepare(dir, order)?.is_none());
    for item in order.iter_mut() {
        item.enabled = true;
    }
    order.sort_by_key(|m| m.name == "Second");
    let plan = mods::plan(order, &game.library)?;
    assert_eq!(plan.files.len(), 2);
    assert_eq!(
        plan.conflicts["scripts/actors.script"],
        ["Перший", "Second"]
    );
    let overlay = mods::prepare(dir, order)?.unwrap();
    let path = overlay.path().to_owned();
    let ltx = fs::read_to_string(path.join("fsgame.ltx"))?;
    assert!(ltx.contains(r"..\..\db\") && ltx.contains(r"..\..\appdata\"));
    assert!(ltx.contains("$arch_dir$|levels") && ltx.contains("$fs_root$|gamedata"));
    assert_eq!(
        fs::read(path.join("gamedata/scripts/actors.script"))?,
        b"second"
    );
    write(&path, "gamedata/textures/only.dds", "modified");
    write(&path, "gamedata/scripts/actors.script", "modified");
    assert_eq!(
        fs::read(dir.join("gamedata/textures/only.dds"))?,
        b"original"
    );
    assert_eq!(
        fs::read(dir.join("gamedata/Scripts/Actors.script"))?,
        b"base"
    );
    assert_eq!(
        fs::read(dir.join("monolith/mods/Second/gamedata/scripts/actors.script"))?,
        b"second"
    );
    drop(overlay);
    assert!(!path.exists());
    order.swap(0, 1);
    let overlay = mods::prepare(dir, order)?.unwrap();
    assert_eq!(
        fs::read(overlay.path().join("gamedata/scripts/actors.script"))?,
        b"first"
    );
    order[1].enabled = false;
    assert!(mods::plan(order, &game.library)?.conflicts.is_empty());
    game.remove("Second")?;
    assert!(dir.join("monolith/trash").read_dir()?.next().is_some());
    assert_eq!(game.state.current().mods.len(), 1);
    assert!(zip.is_file());
    Ok(())
}

#[test]
fn invalid_archives_are_never_published() -> Result<()> {
    let root = fixture();
    let dir = root.path();
    let game = Installation::open(dir)?;
    let archive = dir.join("bad.zip");
    for name in [
        "../escape",
        "x/../../escape",
        r"gamedata\..\escape",
        "C:/escape",
        "/absolute",
        "gamedata/nul.txt",
        "gamedata/foo:bar",
        "folder/gamedata/ambiguous",
    ] {
        zip_file(&archive, &["gamedata/file", name])?;
        assert!(mods::import(dir, &archive).is_err(), "{name}");
        assert!(mods::library(&game.root)?.is_empty());
    }
    assert!(!dir.join("escape").exists());
    Ok(())
}

#[cfg(unix)]
#[test]
fn reject_links_and_ambiguous_case() -> Result<()> {
    let root = fixture();
    let game = Installation::open(root.path())?;
    let source = tempfile::tempdir()?;
    let data = source.path().join("mod/gamedata");
    fs::create_dir_all(&data)?;
    std::os::unix::fs::symlink(root.path(), data.join("escape"))?;
    assert!(mods::import(&game.root, &data).is_err());
    fs::remove_file(data.join("escape"))?;
    write(&data, "a.ltx", "one");
    write(&data, "A.ltx", "two");
    assert!(mods::import(&game.root, &data).is_err());
    Ok(())
}

#[test]
fn profiles_are_persistent_and_independent() -> Result<()> {
    let root = fixture();
    let dir = root.path();
    write(dir, "monolith/mods/Mod/gamedata/test", "data");
    let mut game = Installation::open(dir)?;
    assert!(Installation::open(dir).is_err());
    assert_eq!(game.state.current().settings.width, 1366);
    assert!(game.state.current().settings.debug);
    game.state.duplicate("Інший")?;
    game.state.current_mut().mods[0].enabled = true;
    game.state.current_mut().settings.fps = 120;
    game.save()?;
    drop(game);
    let game = Installation::open(dir)?;
    assert_eq!(game.state.active, 1);
    assert_eq!(game.state.current().settings.fps, 120);
    assert_eq!(game.state.profiles[0].settings.fps, 0);
    assert!(!game.state.profiles[0].mods[0].enabled);
    fs::rename(dir.join("monolith/mods/Mod"), dir.join("moved"))?;
    assert!(mods::prepare(dir, &game.state.current().mods).is_err());
    Ok(())
}

#[test]
fn failed_launch_rolls_back_both_files() -> Result<()> {
    let root = fixture();
    let dir = root.path();
    let game = Installation::open(dir)?;
    let files = ["commandline.txt", "appdata/user.ltx"];
    let before = files.map(|name| fs::read(dir.join(name)).unwrap());
    assert!(game::play(dir, game.state.current()).is_err());
    assert_eq!(before, files.map(|name| fs::read(dir.join(name)).unwrap()));
    assert!(!dir.join("monolith/last_launch.json").exists());
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn engine_receives_profile_and_session_scoped_files() -> Result<()> {
    use std::os::unix::fs::PermissionsExt;
    use std::time::{Duration, Instant};

    let root = fixture();
    let dir = root.path();
    write(
        dir,
        "monolith/mods/Mod/gamedata/scripts/actors.script",
        "new",
    );
    write(dir, "hold", "");
    let mut game = Installation::open(dir)?;
    let profile = game.state.current_mut();
    profile.mods[0].enabled = true;
    profile.settings.debug = false;
    profile.settings.fps = 90;
    profile.settings.prefetch = true;
    write(
        dir,
        "bin/xrEngine",
        r#"#!/bin/sh
set -eu
test "$1" = -r5
test "$2" = -fsltx
test -f "$3"
test "${LD_LIBRARY_PATH%%:*}" = "$PWD/bin"
test "$(cat "$(dirname "$3")/gamedata/scripts/actors.script")" = new
echo "$3" > session.tmp
mv session.tmp session
while [ -f hold ]; do
    sleep 0.02
done
LC_ALL=C sed -i 's/^vid_mode 1366x768/vid_mode 2560x1440/' appdata/user.ltx
"#,
    );
    fs::set_permissions(dir.join("bin/xrEngine"), fs::Permissions::from_mode(0o755))?;
    let mut child = game::play(dir, profile)?;
    let deadline = Instant::now() + Duration::from_secs(5);
    let session_file = dir.join("session");
    while !session_file.is_file() {
        assert!(Instant::now() < deadline, "fake engine did not write session");
        std::thread::sleep(Duration::from_millis(10));
    }
    let rel_fsltx = fs::read_to_string(&session_file)?;
    let rel_fsltx = rel_fsltx.trim();
    let user = fs::read(dir.join("appdata/user.ltx"))?;
    assert!(user.starts_with(b"custom \xff\x82\r\n"));
    let text = String::from_utf8_lossy(&user);
    assert_eq!(text.matches("vid_mode").count(), 1);
    assert!(text.contains("r__framelimit 90"));
    assert_eq!(
        fs::read_to_string(dir.join("commandline.txt"))?.trim(),
        "-r5 -prefetch_sounds -smap2048 -other \"one  two\""
    );
    assert_eq!(
        fs::read_to_string(dir.join("monolith/backup/commandline.txt"))?,
        "-r4 -smap2048 -dbg -other \"one  two\"\n"
    );

    // Overlay and profile stay intact while the spawned engine is still alive.
    assert!(dir.join(rel_fsltx).exists());
    game::cleanup_overlays(dir);
    assert!(dir.join(rel_fsltx).exists());
    game.save()?;
    drop(game);
    let game = Installation::open(dir)?;
    assert!(dir.join(rel_fsltx).exists());
    assert_eq!(game.state.current().settings.width, 1366);
    drop(game);

    // Once the engine exits, next open cleans up the stale overlay and syncs user.ltx.
    fs::remove_file(dir.join("hold"))?;
    assert!(child.wait()?.success());
    let game = Installation::open(dir)?;
    assert!(!dir.join(rel_fsltx).exists());
    assert_eq!(game.state.current().settings.width, 2560);
    assert_eq!(game.state.current().settings.height, 1440);
    Ok(())
}

fn report(game: &Installation, renderer: game::Renderer) -> Result<crate::compat::Report> {
    let plan = mods::plan(&game.state.current().mods, &game.library)?;
    crate::compat::analyze(&game.root, &plan, renderer, || false)
}

fn archive_entry(name: &[u8]) -> Vec<u8> {
    let mut entry = ((name.len() + 16) as u16).to_le_bytes().to_vec();
    entry.extend([0; 12]);
    entry.extend(name);
    entry.extend(8u32.to_le_bytes());
    entry
}

#[test]
fn distinguishes_base_overrides_mod_conflicts_and_renderer_warnings() -> Result<()> {
    use crate::{compat::Issue, game::Renderer};
    let root = fixture();
    let dir = root.path();
    let mut table = archive_entry(br"Scripts\ACTORS.script");
    table.extend(archive_entry(br"scripts\Packed.script"));
    let mut db = vec![0; 8]; // payload chunk
    db.extend(1u32.to_le_bytes());
    db.extend((table.len() as u32).to_le_bytes());
    db.extend(table);
    write(dir, "db/levels/Test.DB0", db);
    write(
        dir,
        "db/broken.xdb",
        [1, 0, 0, 0x80, 4, 0, 0, 0, 255, 255, 255, 255],
    );
    for (name, data) in [
        ("A/gamedata/SCRIPTS/Actors.script", "partial"),
        ("B/gamedata/scripts/actors.script", "final"),
        ("A/gamedata/scripts/packed.script", "packed"),
        ("C/gamedata/scripts/unique.script", "disabled"),
        ("C/gamedata/shaders/r2/off.ps", "disabled"),
        ("A/gamedata/Shaders/R3/SSAO.PS", "DirectX"),
        ("A/gamedata/shaders/r3/README.txt", "documentation"),
        ("A/gamedata/shaders.xr", "materials"),
        ("A/gamedata/shaders/r5/new.hlsl", "code"),
        ("A/gamedata/textures/test.dds", "bad"),
    ] {
        write(dir, &format!("monolith/mods/{name}"), data);
    }
    let mut game = Installation::open(dir)?;
    assert!(report(&game, Renderer::Vulkan)?.rows.is_empty());
    for item in &mut game.state.current_mut().mods {
        item.enabled = item.name != "C";
    }
    let vk = report(&game, Renderer::Vulkan)?;
    assert_eq!(vk.base_count, 2);
    assert_eq!(vk.vk_count, 4);
    assert_eq!(vk.rows.len(), 6);
    assert_eq!(vk.skipped.len(), 1);
    assert!(vk.skipped[0].contains("broken.xdb"));
    assert_eq!(vk.rows[0].vk, Some(Issue::Header));
    let row = |path| vk.rows.iter().find(|r| r.path == path).unwrap();
    assert_eq!(
        row("scripts/actors.script").base.as_deref(),
        Some("gamedata")
    );
    assert_eq!(
        row("scripts/packed.script").base.as_deref(),
        Some("db/levels/Test.DB0")
    );
    assert_eq!(row("shaders/r3/ssao.ps").vk, Some(Issue::LegacyShader));
    assert_eq!(row("shaders/r5/new.hlsl").vk, Some(Issue::LooseShader));
    assert_eq!(row("shaders.xr").vk, Some(Issue::Materials));
    let dx = report(&game, Renderer::Dx11)?;
    assert_eq!(dx.vk_count, 0);
    assert_eq!(dx.rows.len(), 2);
    assert_eq!(dx.base_count, 2);
    Ok(())
}

#[test]
fn vulkan_checks_only_the_effective_texture_and_respects_refresh() -> Result<()> {
    use crate::game::Renderer;
    let root = fixture();
    let dir = root.path();
    let mut dds = vec![0; 136];
    dds[..4].copy_from_slice(b"DDS ");
    dds[84..88].copy_from_slice(b"DXT1");
    for (at, value) in [
        (4, 124_u32),
        (8, 0x1007),
        (12, 4),
        (16, 4),
        (76, 32),
        (80, 4),
    ] {
        dds[at..at + 4].copy_from_slice(&value.to_le_bytes());
    }
    write(dir, "monolith/mods/Bad/gamedata/textures/only.dds", "bad");
    write(dir, "monolith/mods/Fix/gamedata/TEXTURES/Only.DDS", dds);
    let mut game = Installation::open(dir)?;
    for item in &mut game.state.current_mut().mods {
        item.enabled = true;
    }
    let good = report(&game, Renderer::Vulkan)?;
    assert_eq!((good.base_count, good.rows.len(), good.vk_count), (1, 1, 0));
    game.state.current_mut().mods.reverse();
    assert_eq!(report(&game, Renderer::Vulkan)?.vk_count, 1);
    game.state.current_mut().mods[1].enabled = false;
    assert_eq!(report(&game, Renderer::Vulkan)?.vk_count, 0);
    write(
        dir,
        "monolith/mods/Fix/gamedata/textures/new.dds",
        "truncated",
    );
    game.refresh()?;
    assert_eq!(report(&game, Renderer::Vulkan)?.vk_count, 1);
    Ok(())
}

#[test]
fn rejects_file_folder_clashes_before_launch() -> Result<()> {
    let root = fixture();
    let dir = root.path();
    write(dir, "monolith/mods/Mod/gamedata/sCripts", "file");
    let mut game = Installation::open(dir)?;
    game.state.current_mut().mods[0].enabled = true;
    assert!(report(&game, game::Renderer::Vulkan).is_err());
    assert!(mods::prepare(dir, &game.state.current().mods).is_err());
    assert_eq!(
        fs::read(dir.join("gamedata/Scripts/Actors.script"))?,
        b"base"
    );
    Ok(())
}

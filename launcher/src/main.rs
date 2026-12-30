#![cfg_attr(windows, windows_subsystem = "windows")]

mod compat;
mod game;
mod i18n;
mod mods;
mod preferences;
mod shortcut;
mod store;
mod ui;

use anyhow::{Context, Result, bail};
use i18n as tr;
use std::path::PathBuf;
use store::Installation;

fn run() -> Result<()> {
    let loaded = preferences::Preferences::load();
    let prefs = loaded.as_ref().copied().unwrap_or_default();
    prefs.language.activate();
    let mut shortcut = false;
    let mut root = None;
    let mut play = false;
    let mut args = std::env::args_os().skip(1);
    while let Some(arg) = args.next() {
        if arg == "--game" {
            root = Some(PathBuf::from(args.next().context(tr::after_game())?));
        } else if arg == "--play" {
            play = true;
        } else if arg == "--shortcut" {
            shortcut = true;
        } else {
            bail!(tr::usage());
        }
    }
    let exe = std::env::current_exe()?;
    let cwd = std::env::current_dir()?;
    let folder = exe.parent().unwrap();
    let root = root.or_else(|| {
        [folder, cwd.as_path()]
            .into_iter()
            .find(|p| store::is_game(p))
            .map(PathBuf::from)
    });
    if shortcut {
        if play {
            bail!(tr::usage());
        }
        let game = root
            .filter(|path| store::is_game(path))
            .context(tr::specify_game())?;
        return shortcut::create(&std::path::absolute(game)?);
    }
    if play {
        let installation = Installation::open(&root.context(tr::specify_game())?)?;
        let profile = installation.state.current();
        let plan = mods::plan(&profile.mods, &installation.library)?;
        let report = compat::analyze(&installation.root, &plan, profile.settings.renderer, || {
            false
        })?;
        // Keep --play non-interactive. Ordinary overrides need no confirmation.
        for error in report.skipped {
            eprintln!("{} · {error}", tr::partial());
        }
        for row in report.rows {
            if let Some(issue) = row.vk {
                eprintln!(
                    "Vulkan R5 · {} · {} · {}",
                    plan.files[&row.path].name,
                    row.path,
                    issue.detail()
                );
            }
        }
        game::play(&installation.root, profile)?;
        return Ok(());
    }
    ui::run(root, prefs, loaded.err().map(|e| format!("{e:#}")))
}

fn main() -> std::process::ExitCode {
    if let Err(e) = run() {
        eprintln!("{e:#}");
        #[cfg(windows)]
        rfd::MessageDialog::new()
            .set_title("Monolith VK")
            .set_level(rfd::MessageLevel::Error)
            .set_description(format!("{e:#}"))
            .show();
        return std::process::ExitCode::FAILURE;
    }
    std::process::ExitCode::SUCCESS
}

#[cfg(test)]
mod tests;

use crate::{
    i18n::{self as tr, Language},
    store::atomic_write,
};
use anyhow::{Context, Result};
use eframe::egui::ThemePreference;
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

#[derive(Clone, Copy, Default, PartialEq, Debug, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Appearance {
    #[default]
    Dark,
    Light,
    System,
}

impl Appearance {
    pub fn label(self) -> &'static str {
        match self {
            Self::Dark => tr::dark(),
            Self::Light => tr::light(),
            Self::System => tr::system(),
        }
    }

    pub fn preference(self) -> ThemePreference {
        match self {
            Self::Dark => ThemePreference::Dark,
            Self::Light => ThemePreference::Light,
            Self::System => ThemePreference::System,
        }
    }
}

#[derive(Clone, Copy, Default, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Preferences {
    pub theme: Appearance,
    pub language: Language,
}

fn path() -> Result<PathBuf> {
    #[cfg(windows)]
    let dir = std::env::var_os("APPDATA").map(PathBuf::from);
    #[cfg(not(windows))]
    let dir = std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| std::env::home_dir().map(|p| p.join(".config")));
    Ok(dir
        .context(tr::preferences_error())?
        .join("monolith-launcher/settings.json"))
}

impl Preferences {
    pub fn load() -> Result<Self> {
        Self::read(&path()?).context(tr::preferences_error())
    }

    pub fn save(self) -> Result<()> {
        self.write(&path()?).context(tr::preferences_save())
    }

    fn read(path: &Path) -> Result<Self> {
        if !path.try_exists()? {
            return Ok(Self::default());
        }
        Ok(serde_json::from_slice(&std::fs::read(path)?)?)
    }

    fn write(self, path: &Path) -> Result<()> {
        std::fs::create_dir_all(path.parent().unwrap())?;
        atomic_write(path, &serde_json::to_vec_pretty(&self)?)
    }
}

#[test]
fn preferences_round_trip_separately_from_profiles() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let file = dir.path().join("config/settings.json");
    assert_eq!(Preferences::read(&file)?, Preferences::default());
    let mut prefs = Preferences {
        language: Language::En,
        theme: Appearance::Light,
    };
    prefs.write(&file)?;
    assert_eq!(Preferences::read(&file)?, prefs);
    prefs.theme = Appearance::System;
    prefs.write(&file)?;
    assert_eq!(Preferences::read(&file)?, prefs);
    std::fs::write(&file, br#"{"language":"en"}"#)?;
    assert_eq!(Preferences::read(&file)?.theme, Appearance::Dark);
    Ok(())
}

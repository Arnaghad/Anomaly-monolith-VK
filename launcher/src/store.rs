use crate::i18n as tr;
use crate::{
    game::{self, Renderer, Settings},
    mods::{self, Library, Mod},
};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::fs::{self, File};
use std::io::{ErrorKind, Write};
use std::path::{Path, PathBuf};

pub fn read_optional(path: &Path) -> Result<Vec<u8>> {
    match fs::read(path) {
        Ok(data) => Ok(data),
        Err(e) if e.kind() == ErrorKind::NotFound => Ok(Vec::new()),
        Err(e) => Err(e).with_context(|| tr::read(path.display())),
    }
}

pub fn atomic_write(path: &Path, data: &[u8]) -> Result<()> {
    let mut tmp = tempfile::NamedTempFile::new_in(path.parent().unwrap())?;
    tmp.write_all(data)?;
    tmp.as_file().sync_all()?;
    tmp.persist(path)
        .with_context(|| tr::write(path.display()))?;
    Ok(())
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Profile {
    pub name: String,
    pub settings: Settings,
    pub mods: Vec<Mod>,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct State {
    pub active: usize,
    pub profiles: Vec<Profile>,
}

impl State {
    pub fn current(&self) -> &Profile {
        &self.profiles[self.active]
    }

    pub fn current_mut(&mut self) -> &mut Profile {
        &mut self.profiles[self.active]
    }

    pub fn duplicate(&mut self, name: &str) -> Result<()> {
        let name = name.trim();
        ensure!(
            !name.is_empty() && name.chars().count() <= 40,
            tr::name_limits()
        );
        ensure!(
            !self
                .profiles
                .iter()
                .any(|p| p.name.to_lowercase() == name.to_lowercase()),
            tr::profile_exists()
        );
        let mut profile = self.current().clone();
        profile.name = name.to_owned();
        self.active = self.profiles.len();
        self.profiles.push(profile);
        Ok(())
    }

    fn discover(&mut self, library: &Library) {
        // Keep missing entries visible. Silently dropping them could start a
        // saved game without a required mod.
        for profile in &mut self.profiles {
            for name in library.keys() {
                if !profile.mods.iter().any(|item| item.name == *name) {
                    profile.mods.push(Mod {
                        name: name.clone(),
                        enabled: false,
                    });
                }
            }
        }
    }
}

pub struct Installation {
    pub root: PathBuf,
    pub state: State,
    pub library: Library,
    pub renderers: Vec<Renderer>,
    _lock: File,
}

const CONFIG: &str = "monolith/profiles.json";

pub fn is_game(path: &Path) -> bool {
    path.join("fsgame.ltx").is_file() && !game::renderers(path).is_empty()
}

impl Installation {
    pub fn open(path: &Path) -> Result<Self> {
        let root = std::path::absolute(path)?;
        ensure!(is_game(&root), tr::bad_root());
        let renderers = game::renderers(&root);
        let folder = root.join("monolith");
        fs::create_dir_all(folder.join("mods"))?;
        let lock = File::options()
            .create(true)
            .truncate(false)
            .write(true)
            .open(folder.join("launcher.lock"))?;
        lock.try_lock().context(tr::locked())?;
        let mut state: State = if root.join(CONFIG).try_exists()? {
            serde_json::from_slice(&fs::read(root.join(CONFIG))?).context(tr::profile_error())?
        } else {
            let mut settings = Settings::read(&root)?;
            if !renderers.contains(&settings.renderer) {
                settings.renderer = renderers[0];
            }
            State {
                active: 0,
                profiles: vec![Profile {
                    name: "Основний".into(),
                    settings,
                    mods: vec![],
                }],
            }
        };
        ensure!(state.active < state.profiles.len(), tr::bad_index());
        for profile in &state.profiles {
            profile.settings.validate()?;
        }
        game::cleanup_overlays(&root);
        let synced = game::sync_finished_launch(&root, &mut state, &renderers)?;
        let library = mods::library(&root)?;
        state.discover(&library);
        let installation = Self {
            root,
            state,
            library,
            renderers,
            _lock: lock,
        };
        if synced {
            installation.save()?;
        }
        Ok(installation)
    }

    pub fn refresh(&mut self) -> Result<()> {
        self.library = mods::library(&self.root)?;
        self.state.discover(&self.library);
        Ok(())
    }

    pub fn remove(&mut self, name: &str) -> Result<()> {
        if self.library.contains_key(name) {
            mods::archive(&self.root, name)?;
            self.library.remove(name);
        }
        for profile in &mut self.state.profiles {
            profile.mods.retain(|m| m.name != name);
        }
        Ok(())
    }

    pub fn save(&self) -> Result<()> {
        atomic_write(
            &self.root.join(CONFIG),
            &serde_json::to_vec_pretty(&self.state)?,
        )
    }
}

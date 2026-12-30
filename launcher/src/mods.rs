//! A library contains only loose gamedata. Lower rows override earlier rows,
//! using the same case-insensitive paths as X-Ray's CLocatorAPI.
use crate::i18n as tr;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, File};
use std::io::{self, Read};
use std::path::{Path, PathBuf};
use tempfile::TempDir;
use walkdir::WalkDir;
use zip::ZipArchive;

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Mod {
    pub name: String,
    pub enabled: bool,
}

pub type Files = BTreeMap<String, PathBuf>;
pub type Library = BTreeMap<String, Files>;

pub struct Winner {
    pub source: PathBuf,
    pub name: String,
}

#[derive(Default)]
pub struct Plan {
    pub files: BTreeMap<String, Winner>,
    pub conflicts: BTreeMap<String, Vec<String>>,
}

pub fn plan(order: &[Mod], library: &Library) -> Result<Plan> {
    let mut plan = Plan::default();
    for item in order.iter().filter(|item| item.enabled) {
        let files = library
            .get(&item.name)
            .with_context(|| tr::missing_mod(&item.name))?;
        for (key, path) in files {
            let winner = Winner {
                source: path.clone(),
                name: item.name.clone(),
            };
            if let Some(previous) = plan.files.insert(key.clone(), winner) {
                plan.conflicts
                    .entry(key.clone())
                    .or_insert_with(|| vec![previous.name])
                    .push(item.name.clone());
            }
        }
    }
    Ok(plan)
}

// Check both Windows and Unix names even on Linux, so imports remain portable.
fn component(name: &str) -> Result<()> {
    let stem = name
        .split('.')
        .next()
        .unwrap()
        .trim_end()
        .to_ascii_uppercase();
    ensure!(
        !name.is_empty()
            && !name.ends_with(['.', ' '])
            && !name.contains(['/', '\\', ':', '*', '?', '"', '<', '>', '|'])
            && !name.chars().any(char::is_control)
            && !matches!(stem.as_str(), "CON" | "NUL" | "PRN" | "AUX")
            && !((stem.starts_with("COM") || stem.starts_with("LPT"))
                && stem.len() == 4
                && stem.as_bytes()[3].is_ascii_digit()),
        tr::invalid(name)
    );
    Ok(())
}

fn file_key(path: &Path) -> Result<String> {
    let name = path
        .to_str()
        .context(tr::bad_filename())?
        .replace(std::path::MAIN_SEPARATOR, "/");
    for part in name.split('/') {
        component(part)?;
    }
    Ok(name.to_ascii_lowercase())
}

pub(crate) fn scan(folder: &Path) -> Result<Files> {
    let mut files = Files::new();
    for entry in WalkDir::new(folder).follow_root_links(false) {
        let entry = entry?;
        if entry.file_type().is_dir() {
            continue;
        }
        ensure!(
            entry.file_type().is_file(),
            tr::link(entry.path().display())
        );
        let key = file_key(entry.path().strip_prefix(folder)?)?;
        ensure!(
            files.insert(key.clone(), entry.into_path()).is_none(),
            tr::case_duplicate(key)
        );
    }
    Ok(files)
}

pub fn library(root: &Path) -> Result<Library> {
    let mut result = Library::new();
    for entry in fs::read_dir(root.join("monolith/mods"))? {
        let entry = entry?;
        if !entry.file_type()?.is_dir() {
            continue;
        }
        let name = entry
            .file_name()
            .into_string()
            .map_err(|_| anyhow::anyhow!(tr::bad_mod_name()))?;
        component(&name)?;
        let folder = entry.path().join("gamedata");
        let files = scan(&folder).with_context(|| tr::check(folder.display()))?;
        ensure!(!files.is_empty(), tr::empty_mod(name));
        result.insert(name, files);
    }
    Ok(result)
}

const MAX_FILES: usize = 200_000;
const MAX_SIZE: u64 = 16 * 1024 * 1024 * 1024;

fn unzip(source: &Path, target: &Path) -> Result<()> {
    let mut zip = ZipArchive::new(File::open(source)?).context(tr::zip_error())?;
    ensure!(zip.len() <= MAX_FILES, tr::zip_count());
    let mut remaining = MAX_SIZE;
    for i in 0..zip.len() {
        let file = zip.by_index(i)?;
        ensure!(
            !file.is_symlink() && file.enclosed_name().is_some(),
            tr::zip_path()
        );
        let name = file.name().replace('\\', "/");
        let mut path = target.to_owned();
        for part in name.trim_end_matches('/').split('/') {
            component(part)?;
            path.push(part);
        }
        if file.is_dir() {
            continue;
        }
        let size = file.size();
        ensure!(size <= remaining, tr::zip_limit());
        fs::create_dir_all(path.parent().unwrap())?;
        let mut output = File::create_new(&path).with_context(|| tr::zip_write(&name))?;
        let copied = io::copy(&mut file.take(size + 1), &mut output)?;
        ensure!(copied == size, tr::zip_size(name));
        remaining -= copied;
    }
    Ok(())
}

fn find_gamedata(source: &Path) -> Result<PathBuf> {
    let mut found = None;
    let mut walk = WalkDir::new(source).follow_root_links(false).into_iter();
    while let Some(entry) = walk.next() {
        let entry = entry?;
        if entry.file_type().is_dir() && entry.file_name().eq_ignore_ascii_case("gamedata") {
            ensure!(found.is_none(), tr::multiple());
            found = Some(entry.into_path());
            walk.skip_current_dir();
        }
    }
    found.context(tr::missing_data())
}

pub fn import(root: &Path, source: &Path) -> Result<String> {
    let space = root.join("monolith");
    let staging = TempDir::new_in(&space)?;
    let folder = if source.is_dir() {
        let source = source.canonicalize()?;
        ensure!(!space.canonicalize()?.starts_with(&source), tr::separate());
        find_gamedata(&source)?
    } else {
        ensure!(
            source
                .extension()
                .is_some_and(|ext| ext.eq_ignore_ascii_case("zip")),
            tr::formats()
        );
        let unpacked = staging.path().join("unpacked");
        unzip(source, &unpacked)?;
        find_gamedata(&unpacked)?
    };

    let name = if source.is_file() {
        source.file_stem()
    } else if source
        .file_name()
        .is_some_and(|s| s.eq_ignore_ascii_case("gamedata"))
    {
        folder.parent().and_then(Path::file_name)
    } else {
        source.file_name()
    }
    .and_then(|s| s.to_str())
    .context(tr::unknown_name())?;
    component(name)?;
    let dest = space.join("mods").join(name);
    ensure!(!dest.try_exists()?, tr::installed(name));
    let files = scan(&folder)?;
    ensure!(!files.is_empty(), tr::empty_data());
    let prepared = staging.path().join("ready");
    copy_files(&files, &prepared.join("gamedata"))?;
    fs::rename(prepared, dest)?;
    Ok(name.to_owned())
}

pub fn archive(root: &Path, name: &str) -> Result<()> {
    component(name)?;
    let space = root.join("monolith");
    let trash = space.join("trash");
    fs::create_dir_all(&trash)?;
    let bucket = TempDir::new_in(trash)?;
    fs::rename(space.join("mods").join(name), bucket.path().join(name))?;
    let _ = bucket.keep();
    Ok(())
}

// Never hard-link mutable files to their originals. Compute the winners before
// copying so a large overridden file is never copied twice.
fn copy_files(files: &Files, target: &Path) -> Result<()> {
    let mut last_parent = PathBuf::new();
    for (name, source) in files {
        let path = target.join(name);
        let parent = path.parent().unwrap();
        if last_parent != parent {
            fs::create_dir_all(parent)?;
            last_parent = parent.to_owned();
        }
        fs::copy(source, &path).with_context(|| tr::copy(source.display()))?;
    }
    Ok(())
}

// LoadArchive registers packed entries under $fs_root$/gamedata, regardless
// of $game_data$. Keep gamedata next to the new fs-ltx and redirect only
// sibling directories (db, appdata) back to the original game root.
fn relocate_fs(text: &str) -> Result<String> {
    let mut seen = BTreeSet::new();
    let mut out = String::new();
    for line in text.lines() {
        let Some((id, spec)) = line
            .split_once('=')
            .filter(|_| !line.trim_start().starts_with(';'))
        else {
            out.push_str(line);
            out.push_str("\r\n");
            continue;
        };
        let id = id.trim();
        let fields: Vec<_> = spec.split('|').map(str::trim).collect();
        if fields.get(2) == Some(&"$fs_root$") {
            let folder = fields.get(3).context(tr::incomplete())?;
            seen.insert(id);
            if id == "$game_data$" {
                ensure!(
                    folder
                        .trim_end_matches(['/', '\\'])
                        .eq_ignore_ascii_case("gamedata"),
                    tr::standard()
                );
            } else {
                ensure!(
                    !folder.starts_with(['/', '\\']) && !folder.contains(':'),
                    tr::relative()
                );
                let (prefix, rest) = line.split_at(line.match_indices('|').nth(2).unwrap().0 + 1);
                out.push_str(prefix);
                out.push_str(r" ..\..\");
                out.push_str(rest.trim_start());
                out.push_str("\r\n");
                continue;
            }
        }
        out.push_str(line);
        out.push_str("\r\n");
    }
    for required in ["$app_data_root$", "$arch_dir$", "$game_data$"] {
        ensure!(seen.contains(required), tr::fs_alias(required));
    }
    Ok(out)
}

// A file cannot also be a parent directory in the temporary overlay.
pub fn check_layout(plan: &Plan, loose: &Files) -> Result<()> {
    for path in plan.files.keys().chain(loose.keys()) {
        for (i, _) in path.match_indices('/') {
            let parent = &path[..i];
            if let Some(file) = plan.files.get(parent).or_else(|| {
                loose
                    .contains_key(parent)
                    .then(|| plan.files.get(path))
                    .flatten()
            }) {
                anyhow::bail!(tr::file_as_folder(&file.name, parent, path));
            }
        }
    }
    Ok(())
}

pub fn prepare(root: &Path, order: &[Mod]) -> Result<Option<TempDir>> {
    if !order.iter().any(|m| m.enabled) {
        return Ok(None);
    }
    let mapping = relocate_fs(&fs::read_to_string(root.join("fsgame.ltx"))?)?;
    let plan = plan(order, &library(root)?)?;
    let mut files = scan(&root.join("gamedata"))?;
    check_layout(&plan, &files)?;
    files.extend(plan.files.into_iter().map(|(key, file)| (key, file.source)));
    let play = tempfile::Builder::new()
        .prefix("run-")
        .tempdir_in(root.join("monolith"))?;
    copy_files(&files, &play.path().join("gamedata"))?;
    fs::write(play.path().join("fsgame.ltx"), mapping)?;
    Ok(Some(play))
}

//! Analyze the same effective files that the active profile will deploy.
//! A base path override is informational. R5 diagnostics are separate.
mod dds;
mod xdb;

use crate::{
    game::Renderer,
    i18n as tr,
    mods::{self, Plan},
};
use anyhow::Result;
use std::collections::{BTreeSet, HashMap};
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Issue {
    LegacyShader,
    LooseShader,
    Materials,
    Header,
    TooLarge,
    Shape,
    Dimensions,
    Format,
    Truncated,
    Unreadable,
}

impl Issue {
    pub fn detail(self) -> &'static str {
        match self {
            Self::LegacyShader => tr::legacy_shader(),
            Self::LooseShader => tr::loose_shader(),
            Self::Materials => tr::materials(),
            Self::Header => tr::dds_header(),
            Self::TooLarge => tr::dds_size(),
            Self::Shape => tr::dds_shape(),
            Self::Dimensions => tr::dds_dims(),
            Self::Format => tr::dds_format(),
            Self::Truncated => tr::dds_truncated(),
            Self::Unreadable => tr::dds_unreadable(),
        }
    }

    pub fn invalid_texture(self) -> bool {
        !matches!(
            self,
            Self::LegacyShader | Self::LooseShader | Self::Materials | Self::Unreadable
        )
    }
}

fn vulkan(key: &str, source: &Path) -> Option<Issue> {
    if key.ends_with(".dds") {
        return dds::check(source);
    }
    if key == "shaders.xr" {
        return Some(Issue::Materials);
    }
    let shader = key.strip_prefix("shaders/")?;
    let (_, ext) = shader.rsplit_once('.')?;
    if !matches!(
        ext,
        "vs" | "ps"
            | "gs"
            | "hs"
            | "ds"
            | "cs"
            | "s"
            | "h"
            | "hlsl"
            | "hlsli"
            | "fx"
            | "fxh"
            | "glsl"
            | "spv"
    ) {
        return None;
    }
    match shader.split('/').next() {
        Some("r1" | "r2" | "r3" | "r4" | "dx9" | "dx10" | "dx11") => Some(Issue::LegacyShader),
        _ => Some(Issue::LooseShader),
    }
}

pub struct Row {
    pub path: String,
    pub base: Option<String>,
    pub vk: Option<Issue>,
}

#[derive(Default)]
pub struct Report {
    pub rows: Vec<Row>,
    pub base_count: usize,
    pub vk_count: usize,
    pub skipped: Vec<String>,
}

fn archive_dirs(root: &Path) -> Result<Vec<PathBuf>> {
    let ltx = fs::read_to_string(root.join("fsgame.ltx"))?;
    let mut db = PathBuf::from("db");
    let mut dirs = Vec::new();
    for line in ltx.lines() {
        let Some((id, spec)) = line.split(';').next().unwrap().split_once('=') else {
            continue;
        };
        let fields: Vec<_> = spec.split('|').map(str::trim).collect();
        if let [_, _, parent, sub, ..] = fields.as_slice() {
            let folder = sub.replace('\\', "/");
            if folder.starts_with('/')
                || folder.contains(':')
                || folder.split('/').any(|p| p == "..")
            {
                continue;
            }
            if id.trim() == "$arch_dir$" && *parent == "$fs_root$" {
                db = folder.into();
            } else if *parent == "$arch_dir$" {
                dirs.push(folder);
            }
        }
    }
    let db = root.join(db);
    Ok(std::iter::once(db.clone())
        .chain(dirs.iter().map(|d| db.join(d)))
        .collect())
}

fn archives(root: &Path, skipped: &mut Vec<String>) -> Result<BTreeSet<PathBuf>> {
    let mut out = BTreeSet::new();
    for directory in archive_dirs(root)? {
        let entries = match fs::read_dir(&directory) {
            Ok(entries) => entries,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => continue,
            Err(e) => {
                skipped.push(format!("{} ({e})", directory.display()));
                continue;
            }
        };
        for entry in entries {
            let entry = entry?;
            let path = entry.path();
            let ext = path
                .extension()
                .unwrap_or_default()
                .to_string_lossy()
                .to_ascii_lowercase();
            if (ext.starts_with("db") || ext.starts_with("xdb"))
                && !entry.file_name().eq_ignore_ascii_case("thumbs.db")
                && entry.file_type()?.is_file()
            {
                out.insert(path);
            }
        }
    }
    Ok(out)
}

pub fn analyze(
    root: &Path,
    plan: &Plan,
    renderer: Renderer,
    cancelled: impl Fn() -> bool,
) -> Result<Report> {
    let mut report = Report::default();
    if plan.files.is_empty() {
        return Ok(report);
    }
    let loose = mods::scan(&root.join("gamedata"))?;
    mods::check_layout(plan, &loose)?;
    let mut packed = HashMap::new();
    for archive in archives(root, &mut report.skipped)? {
        if cancelled() {
            return Ok(report);
        }
        let label = archive
            .strip_prefix(root)?
            .to_string_lossy()
            .replace('\\', "/");
        let result = xdb::visit(&archive, |key| {
            if !loose.contains_key(key) && plan.files.contains_key(key) {
                packed.insert(key.to_owned(), label.clone());
            }
        });
        if let Err(error) = result {
            report.skipped.push(format!("{label} ({error})"));
        }
    }
    for (path, file) in &plan.files {
        if cancelled() {
            return Ok(report);
        }
        let base = if loose.contains_key(path) {
            Some("gamedata".to_owned())
        } else {
            packed.remove(path)
        };
        let vk = if renderer == Renderer::Vulkan {
            vulkan(path, &file.source)
        } else {
            None
        };
        if base.is_some() || vk.is_some() || plan.conflicts.contains_key(path) {
            report.base_count += usize::from(base.is_some());
            report.vk_count += usize::from(vk.is_some());
            report.rows.push(Row {
                path: path.clone(),
                base,
                vk,
            });
        }
    }
    // Surface invalid textures first, then shader warnings, mod conflicts, and base overrides.
    report.rows.sort_by_key(|row| match row.vk {
        Some(vk) if vk.invalid_texture() => 0,
        Some(_) => 1,
        None if plan.conflicts.contains_key(&row.path) => 2,
        None => 3,
    });
    Ok(report)
}

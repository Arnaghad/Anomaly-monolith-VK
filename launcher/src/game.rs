use crate::i18n as tr;
use crate::{
    mods,
    store::{Profile, atomic_write, read_optional},
};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
struct ProcessId {
    pid: u32,
    start: u64,
}

impl ProcessId {
    #[cfg(target_os = "linux")]
    fn proc_start(pid: u32) -> Option<u64> {
        let stat = fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
        let rparen = stat.rfind(')')?;
        let mut fields = stat[rparen + 1..].split_ascii_whitespace();
        let state = fields.next()?;
        if matches!(state, "Z" | "X" | "x") {
            return None;
        }
        // After skipping state (index 0), index 18 is field 22 (starttime).
        fields.nth(18)?.parse().ok()
    }

    #[cfg(target_os = "linux")]
    fn capture(child: &Child) -> Option<Self> {
        let pid = child.id();
        Some(Self {
            pid,
            start: Self::proc_start(pid)?,
        })
    }

    #[cfg(target_os = "linux")]
    fn is_alive(&self) -> bool {
        Self::proc_start(self.pid) == Some(self.start)
    }

    #[cfg(windows)]
    fn filetime_u64(ft: windows::Win32::Foundation::FILETIME) -> u64 {
        ((ft.dwHighDateTime as u64) << 32) | (ft.dwLowDateTime as u64)
    }

    #[cfg(windows)]
    fn capture(child: &Child) -> Option<Self> {
        use std::os::windows::io::AsRawHandle;
        use windows::Win32::Foundation::{FILETIME, HANDLE};
        use windows::Win32::System::Threading::GetProcessTimes;

        let mut creation = FILETIME::default();
        let mut exit = FILETIME::default();
        let mut kernel = FILETIME::default();
        let mut user = FILETIME::default();
        // SAFETY: child owns a valid process handle for the duration of this call.
        unsafe {
            GetProcessTimes(
                HANDLE(child.as_raw_handle()),
                &mut creation,
                &mut exit,
                &mut kernel,
                &mut user,
            )
            .ok()?;
        }
        Some(Self {
            pid: child.id(),
            start: Self::filetime_u64(creation),
        })
    }

    #[cfg(windows)]
    fn is_alive(&self) -> bool {
        use windows::Win32::Foundation::{CloseHandle, ERROR_ACCESS_DENIED, FILETIME, HANDLE};
        use windows::Win32::System::Threading::{
            GetExitCodeProcess, GetProcessTimes, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION,
        };

        const STILL_ACTIVE_CODE: u32 = 259;

        struct HandleGuard(HANDLE);
        impl Drop for HandleGuard {
            fn drop(&mut self) {
                // SAFETY: HandleGuard uniquely owns the handle returned by OpenProcess.
                unsafe {
                    let _ = CloseHandle(self.0);
                }
            }
        }

        // SAFETY: OpenProcess returns an owned handle on success.
        let handle = match unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, self.pid) }
        {
            Ok(h) => HandleGuard(h),
            Err(e) => return e.code() == ERROR_ACCESS_DENIED.to_hresult(),
        };
        let mut code = 0u32;
        // SAFETY: handle is valid for query access.
        if unsafe { GetExitCodeProcess(handle.0, &mut code) }.is_err() || code != STILL_ACTIVE_CODE
        {
            return false;
        }
        let mut creation = FILETIME::default();
        let mut exit = FILETIME::default();
        let mut kernel = FILETIME::default();
        let mut user = FILETIME::default();
        // SAFETY: handle is valid for query access.
        if unsafe {
            GetProcessTimes(handle.0, &mut creation, &mut exit, &mut kernel, &mut user)
        }
        .is_err()
        {
            return true;
        }
        Self::filetime_u64(creation) == self.start
    }

    #[cfg(not(any(target_os = "linux", windows)))]
    fn capture(_child: &Child) -> Option<Self> {
        None
    }

    #[cfg(not(any(target_os = "linux", windows)))]
    fn is_alive(&self) -> bool {
        false
    }
}

const OVERLAY_SESSION: &str = ".session";
const LAST_LAUNCH: &str = "monolith/last_launch.json";

#[derive(Serialize, Deserialize)]
struct LastLaunch {
    profile: String,
    process: Option<ProcessId>,
}

pub fn cleanup_overlays(root: &Path) {
    let Ok(entries) = fs::read_dir(root.join("monolith")) else {
        return;
    };
    for entry in entries.flatten() {
        let Ok(file_type) = entry.file_type() else {
            continue;
        };
        if !file_type.is_dir() {
            continue;
        }
        if !entry.file_name().to_string_lossy().starts_with("run-") {
            continue;
        }
        let path = entry.path();
        let alive = fs::read(path.join(OVERLAY_SESSION))
            .ok()
            .and_then(|bytes| serde_json::from_slice::<ProcessId>(&bytes).ok())
            .is_some_and(|proc_id| proc_id.is_alive());
        if !alive {
            let _ = fs::remove_dir_all(path);
        }
    }
}

pub fn sync_finished_launch(
    root: &Path,
    state: &mut crate::store::State,
    renderers: &[Renderer],
) -> Result<bool> {
    let marker = root.join(LAST_LAUNCH);
    if !marker.try_exists()? {
        return Ok(false);
    }
    let last: LastLaunch = match fs::read(&marker)
        .ok()
        .and_then(|bytes| serde_json::from_slice(&bytes).ok())
    {
        Some(last) => last,
        None => {
            let _ = fs::remove_file(&marker);
            return Ok(false);
        }
    };
    if last.process.as_ref().is_some_and(ProcessId::is_alive) {
        return Ok(false);
    }
    let _ = fs::remove_file(&marker);
    let Some(profile) = state.profiles.iter_mut().find(|p| p.name == last.profile) else {
        return Ok(false);
    };
    let Ok(disk) = Settings::read(root) else {
        return Ok(false);
    };
    if disk.validate().is_ok() && renderers.contains(&disk.renderer) && profile.settings != disk {
        profile.settings = disk;
        return Ok(true);
    }
    Ok(false)
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Serialize, Deserialize)]
pub enum Renderer {
    #[default]
    Vulkan,
    Dx11,
    Dx10,
    Dx9,
    Dx8,
}

impl Renderer {
    pub fn label(self) -> &'static str {
        match self {
            Self::Vulkan => "Vulkan 1.4  /  R5",
            Self::Dx11 => "DirectX 11  /  R4",
            Self::Dx10 => "DirectX 10  /  R3",
            Self::Dx9 => "DirectX 9  /  R2",
            Self::Dx8 => "DirectX 8  /  R1",
        }
    }

    fn token(self) -> &'static str {
        match self {
            Self::Vulkan => "renderer_r5",
            Self::Dx11 => "renderer_r4",
            Self::Dx10 => "renderer_r3",
            Self::Dx9 => "renderer_r2.5",
            Self::Dx8 => "renderer_r1",
        }
    }

    fn flag(self) -> Option<&'static str> {
        match self {
            Self::Vulkan => Some("-r5"),
            Self::Dx11 => Some("-r4"),
            _ => None,
        }
    }

    fn executable(self, root: &Path) -> Option<PathBuf> {
        let bin = root.join("bin");
        let choices: &[&str] = if cfg!(windows) {
            match self {
                Self::Vulkan => &["AnomalyVK.exe", "xrEngine_R5.exe"],
                Self::Dx11 => &["AnomalyDX11.exe", "AnomalyDX11AVX.exe", "xrEngine.exe"],
                Self::Dx10 => &["AnomalyDX10.exe", "AnomalyDX10AVX.exe"],
                Self::Dx9 => &["AnomalyDX9.exe", "AnomalyDX9AVX.exe"],
                Self::Dx8 => &["AnomalyDX8.exe", "AnomalyDX8AVX.exe"],
            }
        } else if self == Self::Vulkan {
            &["xrEngine"]
        } else {
            &[]
        };
        choices
            .iter()
            .map(|name| bin.join(name))
            .find(|path| path.is_file())
    }
}

pub fn renderers(root: &Path) -> Vec<Renderer> {
    use Renderer::*;
    [Vulkan, Dx11, Dx10, Dx9, Dx8]
        .into_iter()
        .filter(|r| r.executable(root).is_some())
        .collect()
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub enum Screen {
    Borderless,
    Fullscreen,
    Windowed,
}

impl Screen {
    pub fn label(self) -> &'static str {
        match self {
            Self::Borderless => tr::borderless(),
            Self::Fullscreen => tr::fullscreen(),
            Self::Windowed => tr::windowed(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Settings {
    pub renderer: Renderer,
    pub screen: Screen,
    pub width: u32,
    pub height: u32,
    pub fps: u32,
    pub vsync: bool,
    pub render_thread: bool,
    pub hud: u8,
    pub debug: bool,
    pub prefetch: bool,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            renderer: Renderer::Vulkan,
            screen: Screen::Borderless,
            width: 1920,
            height: 1080,
            fps: 0,
            vsync: false,
            render_thread: true,
            hud: 0,
            debug: false,
            prefetch: false,
        }
    }
}

const USER: &str = "appdata/user.ltx";
const CMD: &str = "commandline.txt";

impl Settings {
    pub fn read(root: &Path) -> Result<Self> {
        let mut s = Self::default();
        for line in read_optional(&root.join(USER))?.split(|&c| c == b'\n') {
            let Ok(line) = std::str::from_utf8(line) else {
                continue;
            };
            let mut parts = line.split_ascii_whitespace();
            let (Some(key), Some(val)) = (parts.next(), parts.next()) else {
                continue;
            };
            let on = matches!(val, "on" | "1" | "true");
            match key {
                "renderer" => {
                    if let Some(renderer) = renderers(root).into_iter().find(|r| {
                        r.token() == val
                            || (*r == Renderer::Dx9
                                && matches!(val, "renderer_r2" | "renderer_r2a"))
                    }) {
                        s.renderer = renderer;
                    }
                }
                "vid_mode" => {
                    if let Some((w, h)) = val.split_once('x') {
                        s.width = w.parse().unwrap_or(s.width);
                        s.height = h.parse().unwrap_or(s.height);
                    }
                }
                "rs_screenmode" => {
                    s.screen = match val {
                        "fullscreen" => Screen::Fullscreen,
                        "windowed" => Screen::Windowed,
                        _ => Screen::Borderless,
                    }
                }
                "r__framelimit" => s.fps = val.parse().unwrap_or(0),
                "r5_perf_hud" => s.hud = val.parse().unwrap_or(0),
                "rs_v_sync" => s.vsync = on,
                "r5_render_thread" => s.render_thread = on,
                _ => {}
            }
        }
        let args = read_optional(&root.join(CMD))?;
        for flag in args.split(u8::is_ascii_whitespace) {
            match flag {
                b"-dbg" => s.debug = true,
                b"-no-render-thread" => s.render_thread = false,
                b"-prefetch_sounds" => s.prefetch = true,
                _ => {}
            }
        }
        Ok(s)
    }

    pub fn validate(&self) -> Result<()> {
        ensure!(
            (640..=16384).contains(&self.width) && (480..=16384).contains(&self.height),
            tr::bad_resolution()
        );
        ensure!(self.hud <= 2 && self.fps <= 500, tr::bad_hud());
        Ok(())
    }

    // Only decode keys. Player names and other values may use a legacy code page.
    fn user_ltx(&self, old: &[u8]) -> Vec<u8> {
        let screen = match self.screen {
            Screen::Fullscreen => "fullscreen",
            Screen::Borderless => "borderless",
            Screen::Windowed => "windowed",
        };
        let mut changes = vec![
            ("renderer", self.renderer.token().to_owned()),
            ("vid_mode", format!("{}x{}", self.width, self.height)),
            ("rs_screenmode", screen.to_owned()),
            (
                "rs_v_sync",
                if self.vsync { "on" } else { "off" }.to_owned(),
            ),
            ("r__framelimit", self.fps.to_string()),
        ];
        if self.renderer == Renderer::Vulkan {
            changes.push(("r5_render_thread", u8::from(self.render_thread).to_string()));
            changes.push(("r5_perf_hud", self.hud.to_string()));
        }
        let mut out = Vec::new();
        for line in old.split_inclusive(|&c| c == b'\n') {
            let key = line
                .trim_ascii_start()
                .split(u8::is_ascii_whitespace)
                .next()
                .unwrap_or_default();
            if self.renderer == Renderer::Dx9 && key.eq_ignore_ascii_case(b"renderer") {
                let value = line
                    .trim_ascii()
                    .split(u8::is_ascii_whitespace)
                    .filter(|v| !v.is_empty())
                    .nth(1);
                if let Some(token @ (b"renderer_r2" | b"renderer_r2a")) = value {
                    changes[0].1 = String::from_utf8_lossy(token).into_owned();
                }
            }
            if !matches!(key, b"rs_fullscreen" | b"rs_borderless")
                && !changes
                    .iter()
                    .any(|(name, _)| key.eq_ignore_ascii_case(name.as_bytes()))
            {
                out.extend_from_slice(line);
            }
        }
        if !out.is_empty() && !out.ends_with(b"\n") {
            out.extend_from_slice(b"\r\n");
        }
        for (key, value) in changes {
            out.extend_from_slice(format!("{key} {value}\r\n").as_bytes());
        }
        out
    }

    // xrCore appends commandline.txt to the actual arguments. Remove old
    // switches we own, but preserve other parameters (including -smap).
    fn commandline(&self, old: &[u8]) -> Result<Vec<u8>> {
        let mut out = Vec::new();
        let mut quoted = false;
        for token in old.split_inclusive(u8::is_ascii_whitespace) {
            let word = token.trim_ascii();
            if !quoted {
                ensure!(!matches!(word, b"-ltx" | b"-fsltx"), tr::custom_flags());
                if matches!(
                    word,
                    b"-r1"
                        | b"-r2"
                        | b"-r2a"
                        | b"-r3"
                        | b"-r4"
                        | b"-r5"
                        | b"-dbg"
                        | b"-prefetch_sounds"
                        | b"-no-render-thread"
                ) {
                    continue;
                }
            }
            if word.iter().filter(|&&b| b == b'"').count() % 2 == 1 {
                quoted = !quoted;
            }
            out.extend_from_slice(token);
        }
        ensure!(!quoted, tr::quote());
        let mut flags = Vec::new();
        flags.extend(self.renderer.flag());
        if self.debug {
            flags.push("-dbg");
        }
        if self.prefetch {
            flags.push("-prefetch_sounds");
        }
        let mut result = flags.join(" ").into_bytes();
        if !out.trim_ascii().is_empty() {
            if !result.is_empty() {
                result.push(b' ');
            }
            result.extend_from_slice(out.trim_ascii());
        }
        result.extend_from_slice(b"\r\n");
        ensure!(result.len() < 1500, tr::too_long());
        Ok(result)
    }
}

pub fn play(root: &Path, profile: &Profile) -> Result<Child> {
    let settings = &profile.settings;
    settings.validate()?;
    let engine = settings
        .renderer
        .executable(root)
        .context(tr::engine_missing())?;
    cleanup_overlays(root);
    let overlay = mods::prepare(root, &profile.mods)?;
    let mut command = Command::new(&engine);
    #[cfg(target_os = "linux")]
    {
        // Keep AnomalyVK's Steam overlay bootstrap in staged Linux builds.
        if root.join("AnomalyVK").is_file() {
            command = Command::new(root.join("AnomalyVK"));
        } else {
            let existing = std::env::var_os("LD_LIBRARY_PATH").unwrap_or_default();
            let paths = std::iter::once(root.join("bin"))
                .chain(std::env::split_paths(&existing).filter(|p| !p.as_os_str().is_empty()));
            command.env("LD_LIBRARY_PATH", std::env::join_paths(paths)?);
        }
    }
    command.current_dir(root).args(settings.renderer.flag());
    if let Some(dir) = &overlay {
        command
            .arg("-fsltx")
            .arg(dir.path().strip_prefix(root)?.join("fsgame.ltx"));
    }

    let user_path = root.join(USER);
    let cmd_path = root.join(CMD);
    let user = read_optional(&user_path)?;
    let flags = read_optional(&cmd_path)?;
    let new_flags = settings.commandline(&flags)?;
    let backup = root.join("monolith/backup");
    fs::create_dir_all(&backup)?;
    let had_user = user_path.try_exists()?;
    let had_flags = cmd_path.try_exists()?;
    if had_user {
        atomic_write(&backup.join("user.ltx"), &user)?;
    }
    if had_flags {
        atomic_write(&backup.join(CMD), &flags)?;
    }
    fs::create_dir_all(root.join("appdata"))?;
    atomic_write(&user_path, &settings.user_ltx(&user))?;
    let launch = atomic_write(&cmd_path, &new_flags)
        .and_then(|_| command.spawn().with_context(|| tr::start(engine.display())));
    let child = match launch {
        Ok(child) => child,
        Err(error) => {
            if had_user {
                atomic_write(&user_path, &user)?;
            } else {
                fs::remove_file(user_path)?;
            }
            if had_flags {
                atomic_write(&cmd_path, &flags)?;
            } else if cmd_path.is_file() {
                fs::remove_file(cmd_path)?;
            }
            return Err(error);
        }
    };
    let process = ProcessId::capture(&child);
    if let Some(dir) = overlay {
        // Keep the overlay before any fallible metadata write so a running game never loses its files.
        let path = dir.keep();
        if let Some(proc_id) = &process
            && let Ok(data) = serde_json::to_vec(proc_id)
        {
            let _ = fs::write(path.join(OVERLAY_SESSION), data);
        }
    }
    let last_launch = LastLaunch {
        profile: profile.name.clone(),
        process,
    };
    if let Ok(data) = serde_json::to_vec(&last_launch) {
        let _ = atomic_write(&root.join(LAST_LAUNCH), &data);
    }
    Ok(child)
}

#[test]
fn legacy_renderer_modes_and_unrelated_settings_survive() -> Result<()> {
    let settings = Settings {
        renderer: Renderer::Dx9,
        ..Settings::default()
    };
    let updated = String::from_utf8(
        settings
            .user_ltx(b"renderer renderer_r2a\nrs_fullscreen on\nrs_borderless 1\nr5_perf_hud 2\n"),
    )?;
    assert!(updated.contains("renderer renderer_r2a"));
    assert!(updated.contains("r5_perf_hud 2"));
    assert!(!updated.contains("rs_fullscreen") && !updated.contains("rs_borderless"));
    assert!(settings.commandline(b"-ltx other.ltx").is_err());
    assert!(settings.commandline(b"-fsltx other.ltx").is_err());
    Ok(())
}

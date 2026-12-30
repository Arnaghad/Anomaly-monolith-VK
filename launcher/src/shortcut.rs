use crate::i18n as tr;
use anyhow::{Context, Result};
use std::path::Path;

pub const ICON: &[u8] = include_bytes!("../../src/launcher/anomaly_launcher.ico");
pub const APP_ID: &str = "monolith-launcher";
const TITLE: &str = "S.T.A.L.K.E.R. Anomaly - Monolith VK";

pub fn create(root: &Path) -> Result<()> {
    platform::create(&std::env::current_exe()?, root).context(tr::shortcut_error())
}

#[cfg(not(windows))]
mod platform {
    use super::*;
    use crate::store::atomic_write;
    use std::{env, fs, io::Cursor, os::unix::fs::PermissionsExt, path::PathBuf, process::Command};

    pub fn create(exe: &Path, root: &Path) -> Result<()> {
        let home = env::home_dir().context(tr::shortcut_error())?;
        let data = env::var_os("XDG_DATA_HOME")
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
            .unwrap_or_else(|| home.join(".local/share"));
        let desktop = Command::new("xdg-user-dir")
            .arg("DESKTOP")
            .output()
            .ok()
            .filter(|o| o.status.success())
            .and_then(|o| String::from_utf8(o.stdout).ok())
            .map(|s| PathBuf::from(s.trim_end()))
            .filter(|p| p.is_absolute())
            .unwrap_or_else(|| home.join("Desktop"));
        install(exe, root, &data, &desktop)
    }

    fn path_string(path: &Path) -> Result<&str> {
        path.to_str()
            .filter(|s| !s.chars().any(char::is_control))
            .context(tr::bad_filename())
    }

    // Exec is read first as a desktop-entry string and then as an argument
    // list with field codes. No shell is involved.
    fn quoted(path: &Path) -> Result<String> {
        let mut result = String::from("\"");
        for ch in path_string(path)?.chars() {
            if matches!(ch, '"' | '$' | '`' | '\\') {
                result.push('\\');
            } else if ch == '%' {
                result.push('%');
            }
            result.push(ch);
        }
        result.push('"');
        Ok(result.replace('\\', "\\\\"))
    }

    pub(super) fn install(exe: &Path, root: &Path, data: &Path, desktop: &Path) -> Result<()> {
        let icons = data.join("icons/hicolor/256x256/apps");
        let apps = data.join("applications");
        let filename = format!("{APP_ID}.desktop");
        let icon = icons.join(format!("{APP_ID}.png"));
        let entry = format!(
            "[Desktop Entry]\nType=Application\nName={TITLE}\nExec={} --game {}\nPath={}\nIcon={}\nTerminal=false\nCategories=Game;\nStartupWMClass={APP_ID}\n",
            quoted(exe)?,
            quoted(root)?,
            path_string(root)?.replace('\\', "\\\\"),
            path_string(&icon)?.replace('\\', "\\\\")
        );
        for folder in [&icons, &apps, desktop] {
            fs::create_dir_all(folder)?;
        }
        let mut png = Cursor::new(Vec::new());
        image::load_from_memory(ICON)?.write_to(&mut png, image::ImageFormat::Png)?;
        atomic_write(&icon, png.get_ref())?;
        atomic_write(&apps.join(&filename), entry.as_bytes())?;
        let link = desktop.join(filename);
        atomic_write(&link, entry.as_bytes())?;
        fs::set_permissions(link, fs::Permissions::from_mode(0o755))?;
        Ok(())
    }

    #[test]
    fn shortcut_uses_full_paths_and_original_icon() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let desktop = dir.path().join("Стільниця");
        let root = Path::new("/Games/100% Anomaly");
        let exe = root.join("monolith-launcher");
        install(&exe, root, dir.path(), &desktop)?;
        let link = desktop.join("monolith-launcher.desktop");
        let text = fs::read_to_string(&link)?;
        assert!(text.contains(
            r#"Exec="/Games/100%% Anomaly/monolith-launcher" --game "/Games/100%% Anomaly""#
        ));
        assert_ne!(fs::metadata(link)?.permissions().mode() & 0o100, 0);
        let png = image::open(
            dir.path()
                .join("icons/hicolor/256x256/apps/monolith-launcher.png"),
        )?;
        assert_eq!(png.to_rgba8(), image::load_from_memory(ICON)?.to_rgba8());
        Ok(())
    }
}

#[cfg(windows)]
mod platform {
    use super::*;
    use std::path::PathBuf;
    use windows::{
        Win32::{
            System::Com::{
                CLSCTX_INPROC_SERVER, COINIT_APARTMENTTHREADED, CoCreateInstance, CoInitializeEx,
                CoTaskMemFree, CoUninitialize, IPersistFile,
            },
            UI::Shell::{
                FOLDERID_Desktop, IShellLinkW, KF_FLAG_DEFAULT, SHGetKnownFolderPath, ShellLink,
            },
        },
        core::{HSTRING, Interface},
    };

    pub fn create(exe: &Path, root: &Path) -> Result<()> {
        // Use a dedicated STA even if a GUI library initialized COM in another mode.
        std::thread::scope(|scope| {
            scope
                .spawn(|| {
                    // SAFETY: all shell objects are local to this STA. The shell
                    // allocates the path with CoTaskMemAlloc. Copy it before freeing.
                    unsafe {
                        CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok()?;
                        struct Apartment;
                        impl Drop for Apartment {
                            fn drop(&mut self) {
                                unsafe { CoUninitialize() }
                            }
                        }
                        let _apartment = Apartment;
                        let ptr = SHGetKnownFolderPath(&FOLDERID_Desktop, KF_FLAG_DEFAULT, None)?;
                        let desktop = PathBuf::from(ptr.to_hstring().to_os_string());
                        CoTaskMemFree(Some(ptr.0.cast()));
                        let path = desktop.join(format!("{TITLE}.lnk"));
                        let link: IShellLinkW =
                            CoCreateInstance(&ShellLink, None, CLSCTX_INPROC_SERVER)?;
                        link.SetPath(&HSTRING::from(exe))?;
                        link.SetWorkingDirectory(&HSTRING::from(root))?;
                        link.SetIconLocation(&HSTRING::from(exe), 0)?;
                        if exe.parent() != Some(root) {
                            link.SetArguments(&HSTRING::from(format!(
                                "--game \"{}\"",
                                root.display()
                            )))?;
                        }
                        let file: IPersistFile = link.cast()?;
                        file.Save(&HSTRING::from(path.as_path()), true)?;
                        Ok(())
                    }
                })
                .join()
                .map_err(|_| anyhow::anyhow!(tr::shortcut_error()))?
        })
    }
}

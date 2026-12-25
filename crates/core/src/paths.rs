//! Output paths, atomic unique file reservation, and shell-safe filename sanitization.

use std::fs::OpenOptions;
use std::io::ErrorKind;
use std::path::{Path, PathBuf};

use crate::APP_NAME;

pub fn videos_root() -> PathBuf {
    dirs::video_dir()
        .or_else(|| dirs::home_dir().map(|h| h.join("Videos")))
        .unwrap_or_else(|| PathBuf::from("."))
        .join(APP_NAME)
}

pub fn recordings_dir() -> PathBuf {
    videos_root().join("Recordings")
}

pub fn replays_dir() -> PathBuf {
    videos_root().join("Replays")
}

pub fn screenshots_dir() -> PathBuf {
    dirs::picture_dir()
        .or_else(|| dirs::home_dir().map(|h| h.join("Pictures")))
        .unwrap_or_else(|| PathBuf::from("."))
        .join(APP_NAME)
}

pub fn data_dir() -> PathBuf {
    dirs::config_dir()
        .unwrap_or_else(std::env::temp_dir)
        .join(APP_NAME)
}

/// Strips Windows-forbidden characters AND shell metacharacters (`& % ^ ! ( )`).
pub fn sanitize_filename(raw: &str) -> String {
    let cleaned: String = raw
        .chars()
        .map(|c| {
            if r#"<>:"/\|?*&%^!()"#.contains(c) || c.is_control() {
                ' '
            } else {
                c
            }
        })
        .collect();
    let collapsed = cleaned.split_whitespace().collect::<Vec<_>>().join(" ");
    let trimmed = collapsed
        .chars()
        .take(80)
        .collect::<String>()
        .trim_end_matches(['.', ' '])
        .to_string();
    if trimmed.is_empty() {
        "Capture".into()
    } else {
        trimmed
    }
}

/// Reserves a unique output file atomically so same-second captures append `_2`, `_3`, ...
pub fn reserve_output(base_dir: &Path, kind: &str, app_name: Option<&str>, subfolder: bool, ext: &str) -> std::io::Result<PathBuf> {
    let dir = match (subfolder, app_name) {
        (true, Some(app)) if !app.trim().is_empty() => base_dir.join(sanitize_filename(app)),
        _ => base_dir.to_path_buf(),
    };
    let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S");
    let stem = match app_name {
        Some(app) if !app.trim().is_empty() => format!("{}_{stamp}", sanitize_filename(app)),
        _ => format!("{kind}_{stamp}"),
    };
    std::fs::create_dir_all(&dir)?;
    for n in 1..10_000 {
        let name = if n == 1 {
            format!("{stem}.{ext}")
        } else {
            format!("{stem}_{n}.{ext}")
        };
        let path = dir.join(name);
        match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(_) => return Ok(path),
            Err(e) if e.kind() == ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(e),
        }
    }
    Err(std::io::Error::new(ErrorKind::AlreadyExists, "could not reserve unique filename"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sanitize_strips_forbidden_and_shell_chars() {
        assert_eq!(sanitize_filename(r#"Game: "A&B" (100%!) ^ <test>"#), "Game A B 100 test");
        assert_eq!(sanitize_filename("   ...  "), "Capture");
    }

    #[test]
    fn reserve_never_overwrites() {
        let dir = std::env::temp_dir().join(format!("amberplay-paths-{}", std::process::id()));
        let a = reserve_output(&dir, "Screenshot", Some("TestGame"), true, "png").unwrap();
        let b = reserve_output(&dir, "Screenshot", Some("TestGame"), true, "png").unwrap();
        assert_ne!(a, b);
        assert!(a.parent().unwrap().ends_with("TestGame"));
        let _ = std::fs::remove_dir_all(dir);
    }
}

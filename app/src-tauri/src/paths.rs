//! Nothing of Biopass's lives in the home folder any more (the data is in
//! /var/lib/biopass, see store.rs). What is left here makes the directory
//! model downloads wait in.

use std::fs;
use std::io;
use std::os::unix::fs::{DirBuilderExt, PermissionsExt};
use std::path::Path;

/// Creates `dir` and any missing parents as 0700, then drops group/other
/// bits from `dir` if it already existed with them. See `restrict_mode`.
pub fn ensure_private_dir(dir: &Path) -> io::Result<()> {
    fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(dir)?;
    restrict_mode(dir, 0o700)
}

/// Clears the mode bits of `path` outside `max`. A symlink is left alone
/// (not followed), and so is a path we don't own: only its owner may chmod
/// it, so that is logged, not failed.
fn restrict_mode(path: &Path, max: u32) -> io::Result<()> {
    let meta = fs::symlink_metadata(path)?;
    if meta.file_type().is_symlink() {
        return Ok(());
    }
    let mode = meta.permissions().mode() & 0o7777;
    if mode & !max == 0 {
        return Ok(());
    }
    match fs::set_permissions(path, fs::Permissions::from_mode(mode & max)) {
        Err(e) if e.kind() == io::ErrorKind::PermissionDenied => {
            eprintln!(
                "Leaving {} as {:o}: not ours to chmod ({e})",
                path.display(),
                mode
            );
            Ok(())
        }
        other => other,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(name: &str) -> tempfile::TempDir {
        tempfile::Builder::new()
            .prefix(&format!("biopass-paths-{name}-"))
            .tempdir()
            .unwrap()
    }

    fn mode(path: &Path) -> u32 {
        fs::symlink_metadata(path).unwrap().permissions().mode() & 0o7777
    }

    fn chmod(path: &Path, mode: u32) {
        fs::set_permissions(path, fs::Permissions::from_mode(mode)).unwrap();
    }

    #[test]
    fn private_dir_is_created_0700_with_parents() {
        let tmp = temp_dir("mkdir");
        let faces = tmp.path().join("data").join("faces");
        ensure_private_dir(&faces).unwrap();
        // The umask may clear owner bits too; only group/other must be clear.
        assert_eq!(mode(&faces) & 0o077, 0);
        assert_eq!(mode(&tmp.path().join("data")) & 0o077, 0);
    }

    #[test]
    fn existing_private_dir_loses_group_and_other_bits() {
        let tmp = temp_dir("dir-tighten");
        let faces = tmp.path().join("faces");
        fs::create_dir(&faces).unwrap();
        chmod(&faces, 0o755);
        ensure_private_dir(&faces).unwrap();
        assert_eq!(mode(&faces), 0o700);

        // Only removes bits.
        chmod(&faces, 0o500);
        ensure_private_dir(&faces).unwrap();
        assert_eq!(mode(&faces), 0o500);
        chmod(&faces, 0o700);
    }

    #[test]
    fn private_dir_does_not_chmod_through_symlink() {
        let tmp = temp_dir("dir-link");
        let target = tmp.path().join("elsewhere");
        fs::create_dir(&target).unwrap();
        chmod(&target, 0o755);
        let link = tmp.path().join("faces");
        std::os::unix::fs::symlink(&target, &link).unwrap();
        ensure_private_dir(&link).unwrap();
        assert_eq!(mode(&target), 0o755);
    }

    #[test]
    fn restrict_mode_reports_missing_path() {
        let tmp = temp_dir("missing");
        let err = restrict_mode(&tmp.path().join("nope"), 0o700).unwrap_err();
        assert_eq!(err.kind(), io::ErrorKind::NotFound);
    }
}

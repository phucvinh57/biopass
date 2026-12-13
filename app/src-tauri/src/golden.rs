//! Committed generated files. Rerun with BIOPASS_UPDATE_GENERATED=1 to rewrite.

use std::fs;
use std::path::Path;

pub fn check(relative: &str, generated: &str) {
    let path = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../..")
        .join(relative);
    if std::env::var("BIOPASS_UPDATE_GENERATED").as_deref() == Ok("1") {
        fs::write(&path, generated).unwrap();
        return;
    }
    let committed = fs::read_to_string(&path).unwrap_or_default();
    assert!(
        committed == generated,
        "{relative} is out of date; run \
         `BIOPASS_UPDATE_GENERATED=1 cargo test` in app/src-tauri and commit it"
    );
}

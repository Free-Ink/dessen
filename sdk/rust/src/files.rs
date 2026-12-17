//! Where an app keeps its own files: its settings and its cache, in its own
//! folder (`dsn_fs_app_dir`).
//!
//! Both are flat in that folder, since no call makes folders: `config(b"x")`
//! is `<folder>/x` and `cache(b"x")` is `<folder>/cache-x`. A [`Path`] derefs
//! to its bytes, for the `dsn_fs_*` calls, `Request::save_to` and
//! `image::draw`:
//!
//! ```ignore
//! let path = dessen::files::config("settings")?;
//! dsn_fs_write(&path, &settings);
//! ```
//!
//! A [`Cache`] keeps at most a given number of files, `<folder>/cache-x-0`
//! and on, and reuses the least recently used one's when it is full.

// Only the VM's target has a folder; a host build has the joining alone, for tests.
#![cfg_attr(not(target_arch = "riscv32"), allow(dead_code))]

use crate::{DSN_ERR_INVALID, DSN_ERR_TOO_BIG};
use core::num::NonZeroU8;
use core::ops::Deref;

/// The longest path the host takes.
const PATH_MAX: usize = 255;

/// A path in the app's folder, from [`config`], [`cache`] or a [`Cache`], held inline:
/// 256 bytes. It derefs to its bytes. Its length is never 0 (a path is at
/// least "/x"), which leaves a `Result` of it no bigger.
pub struct Path {
    bytes: [u8; PATH_MAX],
    len: NonZeroU8,
}

impl Path {
    fn new() -> Path {
        Path {
            bytes: [0; PATH_MAX],
            len: NonZeroU8::MIN,
        }
    }

    /// Adds `/<prefix><name>` after the folder's `at` bytes: 0, or
    /// `DSN_ERR_INVALID` for a name that is empty or has a `/`, or
    /// `DSN_ERR_TOO_BIG` past `PATH_MAX`.
    fn join(&mut self, mut at: usize, prefix: &[u8], name: &[u8]) -> i32 {
        if name.is_empty() {
            return DSN_ERR_INVALID;
        }
        for (index, &byte) in b"/".iter().chain(prefix).chain(name).enumerate() {
            if byte == b'/' && index > 0 {
                return DSN_ERR_INVALID; // only in the name: the prefix has none
            }
            let Some(slot) = self.bytes.get_mut(at) else {
                return DSN_ERR_TOO_BIG;
            };
            *slot = byte;
            at += 1;
        }
        // At most PATH_MAX, and past the '/'.
        self.len = NonZeroU8::new(at as u8).unwrap_or(NonZeroU8::MIN);
        0
    }

    /// Puts `tail` at `at`, after the folder and a name, and ends the path
    /// there: its new length, or `DSN_ERR_TOO_BIG` past `PATH_MAX`.
    #[inline(never)]
    fn end_with(&mut self, at: usize, tail: &[u8]) -> i32 {
        let end = at + tail.len();
        let Some(place) = self.bytes.get_mut(at..end) else {
            return DSN_ERR_TOO_BIG;
        };
        place.copy_from_slice(tail);
        // At most PATH_MAX, and past the folder.
        self.len = NonZeroU8::new(end as u8).unwrap_or(NonZeroU8::MIN);
        end as i32
    }
}

impl Deref for Path {
    type Target = [u8];

    fn deref(&self) -> &[u8] {
        &self.bytes[..usize::from(self.len.get())]
    }
}

impl AsRef<[u8]> for Path {
    fn as_ref(&self) -> &[u8] {
        self
    }
}

#[cfg(target_arch = "riscv32")]
mod folder {
    use super::Path;
    use crate::{Error, dsn_fs_app_dir};

    /// The file `name` among the app's settings: `<app folder>/<name>`. A
    /// name that is empty or has a `/` is [`Error::Invalid`]; a path past
    /// 255 bytes is [`Error::TooBig`].
    pub fn config(name: &(impl AsRef<[u8]> + ?Sized)) -> Result<Path, Error> {
        let mut path = Err(Error::Invalid);
        in_app_folder(&mut path, b"", name.as_ref());
        path
    }

    /// The file `name` among the app's cache: `<app folder>/cache-<name>`,
    /// for what it can fetch again. The same rules as [`config`].
    pub fn cache(name: &(impl AsRef<[u8]> + ?Sized)) -> Result<Path, Error> {
        let mut path = Err(Error::Invalid);
        in_app_folder(&mut path, b"cache-", name.as_ref());
        path
    }

    /// Writes the path into `out`, where the caller keeps it, rather than on
    /// a frame of its own to be copied from (256 bytes of stack less).
    #[inline(never)]
    fn in_app_folder(out: &mut Result<Path, Error>, prefix: &[u8], name: &[u8]) {
        *out = Ok(Path::new());
        if let Ok(path) = out {
            let answer = in_folder(path, prefix, name);
            if answer < 0 {
                *out = Err(Error::from(answer));
            }
        }
    }

    /// `<app folder>/<prefix><name>` into `path`: 0, or a `DSN_ERR_*`.
    #[inline(never)]
    pub(super) fn in_folder(path: &mut Path, prefix: &[u8], name: &[u8]) -> i32 {
        let folder = dsn_fs_app_dir(&mut path.bytes);
        match usize::try_from(folder) {
            Ok(folder) => path.join(folder, prefix, name),
            Err(_) => folder,
        }
    }
}

#[cfg(target_arch = "riscv32")]
pub use folder::{cache, config};

mod lru;
#[cfg(target_arch = "riscv32")]
pub use lru::Cache;

#[cfg(test)]
mod tests {
    use super::Path;
    use crate::{DSN_ERR_INVALID, DSN_ERR_TOO_BIG};

    fn joined(folder: &[u8], prefix: &[u8], name: &[u8]) -> Result<Vec<u8>, i32> {
        let mut path = Path::new();
        path.bytes[..folder.len()].copy_from_slice(folder);
        match path.join(folder.len(), prefix, name) {
            0 => Ok(path.to_vec()),
            error => Err(error),
        }
    }

    #[test]
    fn flat_in_the_app_folder() {
        assert_eq!(joined(b"/app", b"", b"settings").unwrap(), b"/app/settings");
        assert_eq!(
            joined(b"/plugins/x", b"cache-", b"a.png").unwrap(),
            b"/plugins/x/cache-a.png"
        );
    }

    #[test]
    fn names_that_are_refused() {
        assert_eq!(joined(b"/app", b"", b""), Err(DSN_ERR_INVALID));
        assert_eq!(joined(b"/app", b"", b"a/b"), Err(DSN_ERR_INVALID));
        assert_eq!(joined(b"/app", b"", b"/"), Err(DSN_ERR_INVALID));
    }

    #[test]
    fn at_most_255_bytes() {
        let folder = [b'f'; 250];
        assert_eq!(joined(&folder, b"", b"abcd").unwrap().len(), 255);
        assert_eq!(joined(&folder, b"", b"abcde"), Err(DSN_ERR_TOO_BIG));
    }
}

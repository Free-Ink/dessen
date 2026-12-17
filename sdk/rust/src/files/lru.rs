//! A bounded cache in the app's folder: at most a given number of files, the
//! least recently used one reused when it is full.
//!
//! The files are named by slot, `<folder>/cache-<name>-<n>` with `n` from 0
//! to the slot count less one, so the folder never holds more of them and
//! nothing is ever listed. The index beside them, `<folder>/cache-<name>.index`,
//! is a format byte ([`FORMAT`]), then an entry of [`ENTRY`] bytes a key: its
//! 32-bit FNV-1a hash, little-endian, and its slot, least recently used
//! first. Each call reads the index into a buffer on its stack and writes it
//! back when it changed.

/// The most slots a cache has, so that its index, read whole onto the stack
/// of each call, stays at 321 bytes.
const MOST: usize = 64;
/// An entry: the key's hash (4 bytes) and its slot (1).
const ENTRY: usize = 5;
/// The index's first byte.
const FORMAT: u8 = 1;

/// A cache's index, as read from the card. Fixed-size entries, so that no
/// access can fall outside them.
struct Index {
    /// Entry 0 is the file's head: its last byte is the format byte, where
    /// the file starts, and the entries follow it as in the file.
    bytes: [u8; ENTRY * (1 + MOST)],
    /// The entries in use, after the head: at most [`MOST`].
    count: usize,
}

/// 32-bit FNV-1a: what names a key in the index.
fn fnv(key: &[u8]) -> [u8; 4] {
    key.iter()
        .fold(0x811c_9dc5_u32, |hash, byte| {
            (hash ^ u32::from(*byte)).wrapping_mul(0x0100_0193)
        })
        .to_le_bytes()
}

impl Index {
    fn new() -> Index {
        Index {
            bytes: [0; ENTRY * (1 + MOST)],
            count: 0,
        }
    }

    /// The head, then [`MOST`] entries.
    fn entries(&mut self) -> &mut [[u8; ENTRY]] {
        self.bytes.as_chunks_mut().0
    }

    /// Where the file is read to: 321 bytes.
    fn file(&mut self) -> &mut [u8] {
        &mut self.bytes[ENTRY - 1..]
    }

    /// Takes what `dsn_fs_read` answered for [`file`](Index::file): its
    /// entries when it is an index, else none (a missing, short or damaged
    /// file).
    fn read(&mut self, answer: i32) {
        self.count = match usize::try_from(answer) {
            Ok(len) if self.bytes[ENTRY - 1] == FORMAT && len % ENTRY == 1 => len / ENTRY,
            _ => 0,
        }
        .min(MOST);
    }

    /// What is written back.
    fn bytes(&mut self) -> &[u8] {
        self.bytes[ENTRY - 1] = FORMAT;
        let end = ENTRY * self.count.min(MOST) + ENTRY;
        &self.bytes[ENTRY - 1..end]
    }

    /// Takes the entries in slots from `slots` on out, telling `dropped`
    /// each slot, and the entry of `hash`: its slot, and whether it was the
    /// most recently used. For `put` when there is none, a slot for it: an
    /// unused one, or the least recently used entry's, which is taken out.
    fn take(
        &mut self,
        hash: [u8; 4],
        slots: u8,
        put: bool,
        mut dropped: impl FnMut(u8),
    ) -> Option<(u8, bool)> {
        let count = self.count.min(MOST);
        let entries = self.entries();
        let mut kept: usize = 0;
        let mut found = None;
        for at in 1..=count {
            let entry = entries[at];
            let slot = entry[ENTRY - 1];
            if slot >= slots {
                dropped(slot);
            } else if entry[..4] == hash {
                found = Some((slot, at == count));
            } else if let Some(place) = entries.get_mut(kept + 1) {
                kept += 1;
                *place = entry;
            }
        }
        let mut kept = kept.min(MOST);
        if found.is_none() && put {
            let slot = if kept >= usize::from(slots) {
                // Full: the least recently used makes room.
                let slot = entries[1][ENTRY - 1];
                for at in 1..kept {
                    entries[at] = entries[at + 1];
                }
                kept -= 1;
                slot
            } else {
                let used = &entries[1..=kept];
                (0..slots)
                    .find(|slot| !used.iter().any(|entry| entry[ENTRY - 1] == *slot))
                    .unwrap_or(0)
            };
            found = Some((slot, false));
        }
        self.count = kept;
        found
    }

    /// Adds `hash` in `slot` as the most recently used.
    fn push(&mut self, hash: [u8; 4], slot: u8) {
        let count = (self.count + 1).min(MOST);
        let mut entry = [slot; ENTRY];
        entry[..4].copy_from_slice(&hash);
        self.entries()[count] = entry;
        self.count = count;
    }
}

#[cfg(target_arch = "riscv32")]
mod card {
    use super::{Index, MOST, fnv};
    use crate::files::{Path, folder::in_folder};
    use crate::{Error, dsn_fs_delete, dsn_fs_read, dsn_fs_read_at, dsn_fs_write};

    /// A cache of at most a given number of files in the app's folder,
    /// `<app folder>/cache-<name>-<n>`, beside its index,
    /// `<app folder>/cache-<name>.index`; when it is full, a new key takes
    /// the least recently used one's file.
    ///
    /// ```ignore
    /// let pictures = files::Cache::new("pictures", 32);
    /// if let Some(path) = pictures.get(key) {
    ///     // use the file at `path`
    /// } else {
    ///     let path = pictures.put(key)?;
    ///     // write the file at `path`; on failure: pictures.remove(key)
    /// }
    /// ```
    ///
    /// A key is any bytes; the index keeps its 32-bit FNV-1a hash, so two
    /// keys with the same hash share a file. A missing or damaged index is
    /// an empty cache. A cache made again with fewer slots drops the keys in
    /// the slots past them and deletes their files. `files::cache` names
    /// of the form `<name>-<n>` or `<name>.index` are this cache's files.
    /// Each call reads the index (and may write it) through 325 bytes of
    /// its stack, besides the path.
    pub struct Cache<'name> {
        name: &'name [u8],
        slots: u8,
    }

    #[derive(Clone, Copy, PartialEq, Eq)]
    enum Op {
        Get,
        Put,
        Remove,
    }

    impl<'name> Cache<'name> {
        /// The cache `name` (no `/`, not empty, as [`files::cache`]'s), of
        /// `slots` files: 1 to 64, a count outside taken as the nearer end.
        ///
        /// [`files::cache`]: crate::files::cache
        pub fn new(name: &'name (impl AsRef<[u8]> + ?Sized), slots: usize) -> Cache<'name> {
            Cache {
                name: name.as_ref(),
                slots: slots.clamp(1, MOST) as u8,
            }
        }

        /// The file of `key`, as [`put`](Cache::put) gave it, which becomes
        /// the most recently used; `None` when the cache does not hold it,
        /// or its file is gone (it is then dropped), or the name is refused.
        pub fn get(&self, key: &(impl AsRef<[u8]> + ?Sized)) -> Option<Path> {
            let mut out = Some(Path::new());
            if let Some(path) = &mut out
                && self.open(Op::Get, key.as_ref(), path) <= 0
            {
                out = None;
            }
            out
        }

        /// A file for `key` to write, deleted, as the most recently used: the
        /// key's own when it has one, else an unused one, else the least
        /// recently used key's, which is dropped. When the write fails,
        /// [`remove`](Cache::remove) the key. [`Error::Invalid`] for a name
        /// it refuses, [`Error::TooBig`] for a path past 255 bytes,
        /// [`Error::Io`] when the index cannot be written.
        pub fn put(&self, key: &(impl AsRef<[u8]> + ?Sized)) -> Result<Path, Error> {
            let mut out = Ok(Path::new());
            if let Ok(path) = &mut out {
                let answer = self.open(Op::Put, key.as_ref(), path);
                if answer < 0 {
                    out = Err(Error::from(answer));
                }
            }
            out
        }

        /// Drops `key` and deletes its file.
        pub fn remove(&self, key: &(impl AsRef<[u8]> + ?Sized)) {
            self.drop_key(key.as_ref());
        }

        /// [`remove`](Cache::remove), with the path on a frame of its own
        /// rather than the caller's.
        #[inline(never)]
        fn drop_key(&self, key: &[u8]) {
            self.open(Op::Remove, key, &mut Path::new());
        }

        /// Does `op` for `key`, with `path` for the paths: the length of the
        /// key's path for a hit or a put, 0 for a miss or a remove, or a
        /// `DSN_ERR_*`.
        #[inline(never)]
        fn open(&self, op: Op, key: &[u8], path: &mut Path) -> i32 {
            let folder = in_folder(path, b"cache-", self.name);
            if folder < 0 {
                return folder;
            }
            let base = path.len();
            let named = path.end_with(base, b".index");
            if named < 0 {
                return named;
            }
            let mut index = Index::new();
            let read = dsn_fs_read(path, index.file());
            index.read(read);
            let hash = fnv(key);
            let taken = index.take(hash, self.slots, op == Op::Put, |slot| {
                slot_file(path, base, slot);
                dsn_fs_delete(path);
            });
            let Some((slot, last)) = taken else {
                return 0;
            };
            // The index's path fitted, so a slot's (3 bytes, not 6) does.
            let len = slot_file(path, base, slot);
            let keep = if op == Op::Get {
                dsn_fs_read_at(path, 0, &mut [0]) >= 0
            } else {
                dsn_fs_delete(path);
                op == Op::Put
            };
            if keep {
                if op == Op::Get && last {
                    return len; // already the most recently used
                }
                index.push(hash, slot);
            }
            path.end_with(base, b".index");
            let saved = dsn_fs_write(path, index.bytes());
            if op == Op::Put && saved < 0 {
                return saved;
            }
            if keep { slot_file(path, base, slot) } else { 0 }
        }
    }

    /// The file of `slot`: `-<slot>` after the name, at `base`.
    fn slot_file(path: &mut Path, base: usize, slot: u8) -> i32 {
        let tail = [b'-', b'0' + slot / 10, b'0' + slot % 10];
        let ones = [b'-', tail[2]];
        path.end_with(base, if slot < 10 { &ones } else { &tail })
    }
}

#[cfg(target_arch = "riscv32")]
pub use card::Cache;

#[cfg(test)]
mod tests {
    use super::{FORMAT, Index, MOST, fnv};

    /// An index read from `bytes`.
    fn read(bytes: &[u8]) -> Index {
        let mut index = Index::new();
        index.file()[..bytes.len()].copy_from_slice(bytes);
        index.read(bytes.len() as i32);
        index
    }

    fn slots(index: &mut Index) -> Vec<u8> {
        index.bytes()[1..].chunks(5).map(|entry| entry[4]).collect()
    }

    /// Takes `key` out as `put` does, and puts it back as the most recently used.
    fn put(index: &mut Index, key: &[u8], slots: u8) -> u8 {
        let (slot, _) = index.take(fnv(key), slots, true, |_| {}).unwrap();
        index.push(fnv(key), slot);
        slot
    }

    #[test]
    fn known_hashes() {
        assert_eq!(fnv(b""), 0x811c_9dc5_u32.to_le_bytes());
        assert_eq!(fnv(b"a"), 0xe40c_292c_u32.to_le_bytes());
        assert_eq!(fnv(b"foobar"), 0xbf9c_f968_u32.to_le_bytes());
    }

    #[test]
    fn damaged_or_short_is_empty() {
        for bytes in [&b""[..], b"\x01\x02", b"\x02\x00\x00\x00\x00\x00", b"x"] {
            assert_eq!(read(bytes).bytes(), [FORMAT]);
        }
        assert_eq!(Index::new().bytes(), [FORMAT]);
        let mut index = Index::new();
        index.read(crate::DSN_ERR_IO);
        assert_eq!(index.bytes(), [FORMAT]);
    }

    #[test]
    fn unused_slots_then_the_least_recently_used() {
        let mut index = Index::new();
        assert_eq!(put(&mut index, b"a", 3), 0);
        assert_eq!(put(&mut index, b"b", 3), 1);
        assert_eq!(put(&mut index, b"c", 3), 2);
        // "a" used again (as get does): "b" is now the least recently used.
        assert_eq!(index.take(fnv(b"a"), 3, false, |_| {}), Some((0, false)));
        index.push(fnv(b"a"), 0);
        assert_eq!(index.take(fnv(b"a"), 3, false, |_| {}), Some((0, true)));
        index.push(fnv(b"a"), 0);
        assert_eq!(slots(&mut index), [1, 2, 0]);
        assert_eq!(put(&mut index, b"d", 3), 1);
        assert_eq!(index.take(fnv(b"b"), 3, false, |_| {}), None);
        assert_eq!(slots(&mut index), [2, 0, 1]);
        // A key put again keeps its slot.
        assert_eq!(put(&mut index, b"a", 3), 0);
        assert_eq!(slots(&mut index), [2, 1, 0]);
        // Taken out, a slot is free again, the lowest first.
        assert_eq!(index.take(fnv(b"c"), 3, false, |_| {}), Some((2, false)));
        assert_eq!(put(&mut index, b"e", 3), 2);
        // Read back as written.
        let written = index.bytes().to_vec();
        assert_eq!(read(&written).bytes(), written);
    }

    #[test]
    fn fewer_slots_drop_the_rest() {
        let mut index = Index::new();
        for slot in [3, 0, 5, 1] {
            index.push([slot; 4], slot);
        }
        let mut dropped = Vec::new();
        assert_eq!(
            index.take([9; 4], 2, false, |slot| dropped.push(slot)),
            None
        );
        assert_eq!(dropped, [3, 5]);
        assert_eq!(slots(&mut index), [0, 1]);
        assert_eq!(index.take([1; 4], 2, false, |_| {}), Some((1, true)));
    }

    #[test]
    fn never_past_the_most() {
        let mut index = Index::new();
        for slot in 0..=255 {
            index.push([slot; 4], slot);
        }
        assert_eq!(index.bytes().len(), 1 + 5 * MOST);
        let written = index.bytes().to_vec();
        assert_eq!(read(&written).count, MOST);
    }
}

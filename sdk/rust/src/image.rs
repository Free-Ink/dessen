//! Pictures: a 1-bit BMP on the card, drawn in strips of rows.
//!
//! `dsn_image_convert` makes a JPEG or PNG a 1-bit BMP on the card, by the
//! host's own converter; [`draw`] draws such a BMP. The picture never sits in
//! app memory: it is read and drawn a strip at a time, through a 512-byte
//! buffer on `draw`'s stack.
//!
//! ```ignore
//! let bmp = dessen::files::cache("cover.bmp")?;
//! if dsn_image_convert(b"/books/cover.jpg", &bmp, 200) == 0 {
//!     dessen::image::draw(&bmp, 20, 40)?;
//! }
//! ```

// Only the VM's target draws; a host build has the reading alone, for tests.
#![cfg_attr(not(target_arch = "riscv32"), allow(dead_code))]

use crate::Error;

/// The strip buffer: 512 bytes, so a row of up to 4,096 pixels.
const STRIP: usize = 512;
/// A BMP's file header and info header, as far as `draw` reads them.
const HEADER: usize = 54;

/// What [`draw`] reads from a BMP's header.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Bmp {
    /// Where the rows start in the file.
    pixels: u32,
    /// Where the palette starts: after the info header.
    palette: u32,
    width: usize,
    rows: usize,
    /// The rows run top-down (a negative height), as the host's converter
    /// writes them; else bottom-up.
    top_down: bool,
}

/// The little-endian word at `at` (a constant, so no check is left).
fn word(head: &[u8; HEADER], at: usize) -> u32 {
    u32::from_le_bytes([head[at], head[at + 1], head[at + 2], head[at + 3]])
}

impl Bmp {
    /// An uncompressed 1-bit BMP's header: [`Error::Format`] for anything
    /// else, [`Error::TooBig`] for a row wider than the strip buffer.
    fn read(head: &[u8]) -> Result<Bmp, Error> {
        let Some(head) = head
            .get(..HEADER)
            .and_then(|whole| <&[u8; HEADER]>::try_from(whole).ok())
        else {
            return Err(Error::Format);
        };
        let width = word(head, 18) as i32;
        let height = word(head, 22) as i32;
        // At 26, one plane and one bit a pixel; at 30, no compression.
        if head[..2] != *b"BM"
            || word(head, 26) != 0x1_0001
            || word(head, 30) != 0
            || width <= 0
            || height == 0
            || !(-32767..=32767).contains(&height)
        {
            return Err(Error::Format);
        }
        if width as usize > 8 * STRIP {
            return Err(Error::TooBig);
        }
        Ok(Bmp {
            pixels: word(head, 10),
            palette: word(head, 14).wrapping_add(14),
            width: width as usize,
            rows: height.unsigned_abs() as usize,
            top_down: height < 0,
        })
    }

    /// A row's bytes in the file: padded to 4.
    fn stride(&self) -> usize {
        self.width.div_ceil(32) * 4
    }

    /// A row's bytes as `dsn_bitmap` takes it.
    fn bytes(&self) -> usize {
        self.width.div_ceil(8)
    }
}

/// `count` rows read into `strip`, `stride` bytes apart, packed to `bytes`
/// each, and turned the right way up when the file is bottom-up. The rows fit
/// the strip (`count * stride` is at most [`STRIP`]); the indices are taken
/// modulo its size all the same, so no check or panic is compiled in.
fn pack(strip: &mut [u8; STRIP], count: usize, stride: usize, bytes: usize, bottom_up: bool) {
    for row in 1..count {
        for at in 0..bytes {
            strip[(row * bytes + at) % STRIP] = strip[(row * stride + at) % STRIP];
        }
    }
    for row in 0..if bottom_up { count / 2 } else { 0 } {
        for at in 0..bytes {
            strip.swap(
                (row * bytes + at) % STRIP,
                ((count - 1 - row) * bytes + at) % STRIP,
            );
        }
    }
}

#[cfg(target_arch = "riscv32")]
mod drawing {
    use super::{Bmp, HEADER, STRIP, pack};
    use crate::{
        DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BITMAP_MASK, DSN_BLACK, DSN_WHITE, Error, dsn_bitmap,
        dsn_fill, dsn_fs_read_at, dsn_screen,
    };

    /// Draws the 1-bit BMP at `path` (as `dsn_image_convert` writes it) with
    /// its top-left corner at (`x`, `y`), at its own size: its rectangle
    /// white, then its ink black. Rows top-down or bottom-up, either palette
    /// order. [`Error::Io`] when the file cannot be read, [`Error::Format`]
    /// for one that is not an uncompressed 1-bit BMP, [`Error::TooBig`] for
    /// one wider than 4,096 pixels. Strips off the top or the bottom of the
    /// screen are not read.
    pub fn draw(path: &(impl AsRef<[u8]> + ?Sized), x: i32, y: i32) -> Result<(), Error> {
        draw_bmp(path.as_ref(), x, y)
    }

    #[inline(never)]
    fn draw_bmp(path: &[u8], x: i32, y: i32) -> Result<(), Error> {
        let mut strip = [0u8; STRIP];
        let read = Error::check(dsn_fs_read_at(path, 0, &mut strip[..HEADER]))? as usize;
        let bmp = Bmp::read(strip.get(..read).unwrap_or_default())?;
        // The first palette entry: dark, its clear bits are ink.
        if dsn_fs_read_at(path, bmp.palette, &mut strip[..4]) != 4 {
            return Err(Error::Format);
        }
        let dark = u32::from(strip[0]) + u32::from(strip[1]) + u32::from(strip[2]) < 384;
        let format = if dark { DSN_BITMAP_MASK } else { DSN_BITMAP_BW };
        let (stride, bytes) = (bmp.stride(), bmp.bytes());
        let per = STRIP / stride;
        let bottom = (dsn_screen() & 0xffff) as i32;
        let (width, rows) = (bmp.width as i32, bmp.rows);
        dsn_fill(x, y, width, rows as i32, DSN_WHITE);
        let mut top = 0;
        while top < rows {
            let count = (rows - top).min(per);
            let at = y + top as i32;
            if at + count as i32 > 0 && at < bottom {
                // A bottom-up file keeps these rows the other way round.
                let first = if bmp.top_down {
                    top
                } else {
                    rows - top - count
                };
                let offset = bmp.pixels.wrapping_add((first * stride) as u32);
                let rows_read = strip.get_mut(..count * stride).unwrap_or_default();
                let read = dsn_fs_read_at(path, offset, rows_read);
                if read != (count * stride) as i32 {
                    return Err(if read < 0 {
                        Error::from(read)
                    } else {
                        Error::Format
                    });
                }
                pack(&mut strip, count, stride, bytes, !bmp.top_down);
                let rows_drawn = count as i32;
                dsn_bitmap(
                    x,
                    at,
                    width,
                    rows_drawn,
                    strip.get(..count * bytes).unwrap_or_default(),
                    width,
                    rows_drawn,
                    format,
                    DSN_BITMAP_CENTER,
                    DSN_BLACK,
                    0,
                );
            }
            top += per;
        }
        Ok(())
    }
}

#[cfg(target_arch = "riscv32")]
pub use drawing::draw;

#[cfg(test)]
mod tests {
    use super::{Bmp, Error, STRIP, pack};

    /// The header CrossPoint's converter writes: 1 bit, top-down.
    fn header(width: i32, height: i32, bits: u16) -> Vec<u8> {
        let mut head = vec![0u8; 62];
        head[..2].copy_from_slice(b"BM");
        head[10..14].copy_from_slice(&62u32.to_le_bytes());
        head[14..18].copy_from_slice(&40u32.to_le_bytes());
        head[18..22].copy_from_slice(&width.to_le_bytes());
        head[22..26].copy_from_slice(&height.to_le_bytes());
        head[26..28].copy_from_slice(&1u16.to_le_bytes());
        head[28..30].copy_from_slice(&bits.to_le_bytes());
        head
    }

    #[test]
    fn reads_the_converters_header() {
        let bmp = Bmp::read(&header(60, -90, 1)).unwrap();
        assert_eq!(
            bmp,
            Bmp {
                pixels: 62,
                palette: 54,
                width: 60,
                rows: 90,
                top_down: true
            }
        );
        assert_eq!((bmp.stride(), bmp.bytes()), (8, 8));
        assert!(!Bmp::read(&header(33, 10, 1)).unwrap().top_down);
    }

    #[test]
    fn refuses_what_it_cannot_draw() {
        assert_eq!(Bmp::read(&header(60, -90, 24)), Err(Error::Format));
        assert_eq!(Bmp::read(&header(0, -90, 1)), Err(Error::Format));
        assert_eq!(Bmp::read(&header(60, 0, 1)), Err(Error::Format));
        assert_eq!(Bmp::read(&header(60, -90, 1)[..40]), Err(Error::Format));
        let mut compressed = header(60, -90, 1);
        compressed[30] = 1;
        assert_eq!(Bmp::read(&compressed), Err(Error::Format));
        assert_eq!(Bmp::read(&header(4097, -1, 1)), Err(Error::TooBig));
        assert!(Bmp::read(&header(4096, -1, 1)).is_ok());
    }

    #[test]
    fn packs_rows_and_turns_a_bottom_up_file() {
        // Three rows of 2 bytes, each padded to 4: 1 2 _ _ | 3 4 _ _ | 5 6 _ _.
        let rows = [1, 2, 0, 0, 3, 4, 0, 0, 5, 6, 0, 0];
        let mut strip = [0u8; STRIP];
        strip[..rows.len()].copy_from_slice(&rows);
        pack(&mut strip, 3, 4, 2, false);
        assert_eq!(strip[..6], [1, 2, 3, 4, 5, 6]);
        strip[..rows.len()].copy_from_slice(&rows);
        pack(&mut strip, 3, 4, 2, true);
        assert_eq!(strip[..6], [5, 6, 3, 4, 1, 2]);
        // A full strip of 1-byte rows, 4 bytes apart: 128 of them.
        for (row, four) in strip.chunks_mut(4).enumerate() {
            four[0] = row as u8;
        }
        pack(&mut strip, 128, 4, 1, true);
        assert!((0..128).all(|row| strip[row] == 127 - row as u8));
    }
}

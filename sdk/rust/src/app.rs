//! What the board must have for the app to run.

use crate::{
    DSN_ALIGN_CENTER, DSN_EXIT_NEEDS, DSN_FONT_BODY, dsn_clear, dsn_device, dsn_exit,
    dsn_line_height, dsn_refresh, dsn_screen, dsn_text_box, dsn_wait_event,
};

/// Something an app cannot run without.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Need {
    /// A touch panel.
    Touch,
    /// Physical keys.
    Buttons,
    /// PSRAM: room for large buffers.
    Psram,
}

/// `dsn_device_info`: its size, and where its flags are.
const DEVICE_INFO: usize = 24;
const HAS_TOUCH: usize = 18;
const HAS_BUTTONS: usize = 19;
const HAS_PSRAM: usize = 21;

/// Returns when the board has `need`. Else it says what is missing, waits for
/// a key or a tap, and ends the app with [`DSN_EXIT_NEEDS`] (103), "this
/// board cannot drive the app". Call it once per need, first thing.
///
/// A manifest's `"requires"` lets a launcher leave the app out before it
/// runs; this is for an app that a host started anyway.
pub fn require(need: Need) {
    if !has(need) {
        refuse(match need {
            Need::Touch => b"This app needs a touch screen.",
            Need::Buttons => b"This app needs buttons.",
            Need::Psram => b"This app needs more memory than this reader has.",
        });
    }
}

/// Whether the board has `need`: for an app that runs without it and
/// adapts, keeping more with PSRAM, say, or offering keys a touch board
/// lacks. C reads the same from `dsn_device_info`.
pub fn has(need: Need) -> bool {
    let mut info = [0u8; DEVICE_INFO];
    dsn_device(&mut info);
    info[match need {
        Need::Touch => HAS_TOUCH,
        Need::Buttons => HAS_BUTTONS,
        Need::Psram => HAS_PSRAM,
    }] != 0
}

/// Says `missing` in the middle of the screen, waits, and ends the app.
#[inline(never)]
fn refuse(missing: &[u8]) -> ! {
    let screen = dsn_screen();
    let (width, height) = ((screen >> 16) as i32, (screen & 0xffff) as i32);
    let line = dsn_line_height(DSN_FONT_BODY);
    dsn_clear();
    dsn_text_box(
        line,
        (height - 3 * line) / 2,
        width - 2 * line,
        3 * line,
        missing,
        DSN_FONT_BODY,
        DSN_ALIGN_CENTER,
        3,
        0,
    );
    dsn_refresh();
    dsn_wait_event();
    // exit never returns; the loop only satisfies `!`
    loop {
        dsn_exit(DSN_EXIT_NEEDS);
    }
}

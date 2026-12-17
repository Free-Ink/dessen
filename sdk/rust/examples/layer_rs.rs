// The app-side layer on the VM, run by `make rust-sdk`: `files` (paths in the
// app's folder, here /app, and a bounded cache), `http` (requests and downloads against the
// runner's fixtures, as nettest.c has them), `image` (on apps/imagetest's
// cover.png, copied to the storage root), `app::has` and `app::require`. Exits 0 on
// success, or the number of the first check that failed.
//
// The input is "b", the Back that stops the stalled download (check 13).
// Last it requires a touch panel: on a board with one (DESSEN_BOARD=both) it
// exits 0, on one without it says so, waits for a key and exits 103.
#![no_std]
#![no_main]
#![forbid(unsafe_code)]

use dessen::app::{Need, has, require};
use dessen::http::Request;
use dessen::{
    DSN_ERR_IO, DSN_EV_BACK, Error, dsn_fs_delete, dsn_fs_list, dsn_fs_read, dsn_fs_write,
    dsn_image_convert, dsn_wait_event, ev_type, files, image,
};

fn check(number: i32, ok: bool) -> Result<(), i32> {
    if ok { Ok(()) } else { Err(number) }
}

fn checks() -> Result<(), i32> {
    // 1: the runner's board has keys.
    require(Need::Buttons);
    // 27: and no PSRAM (DESSEN_PSRAM is not set).
    check(27, has(Need::Buttons) && !has(Need::Psram))?;

    // 2-6: config and cache paths, flat in the app's folder.
    let settings = files::config("settings").map_err(|_| 2)?;
    check(2, *settings == *b"/app/settings")?;
    let cover = files::cache(b"cover.png").map_err(|_| 3)?;
    check(3, *cover == *b"/app/cache-cover.png")?;
    check(4, files::config("").err() == Some(Error::Invalid))?;
    check(5, files::cache("a/b").err() == Some(Error::Invalid))?;
    let mut back = [0u8; 32];
    check(
        6,
        dsn_fs_write(&settings, b"dark") == 0 && dsn_fs_read(&settings, &mut back) == 4,
    )?;

    // 7-8: a request and its answer in one buffer; a 404 is a status.
    let mut buf = [0u8; 256];
    let answer = Request::get("https://example.test/hello")
        .send(&mut buf)
        .map_err(|_| 7)?;
    check(7, answer.status == 200 && answer.body == b"hello world")?;
    let missing = Request::get("https://example.test/missing")
        .header("Accept", "*/*")
        .send(&mut buf)
        .map_err(|_| 8)?;
    check(8, missing.status == 404 && missing.body == b"nope")?;

    // 9-12: downloads: a header the fixture requires, else Denied; a request
    // past the short head (a 300-byte header) on the long one; a line break.
    let locked = Request::get("https://example.test/locked.bin");
    check(9, locked.save_to(&cover) == Err(Error::Denied))?;
    let allowed = locked.header("Authorization", "Basic dTpw");
    check(10, allowed.save_to(&cover) == Ok(6))?;
    let pad = [b'p'; 300];
    let long = Request::get("https://example.test/book.bin").header("X-Pad", &pad[..]);
    check(11, long.save_to("/fetched.bin") == Ok(19))?;
    let broken = Request::get("https://example.test/book.bin").header("X-A", "1\nHost: b");
    check(12, broken.save_to("/fetched.bin") == Err(Error::Invalid))?;

    // 13: a server gone silent, stopped by Back; 26: that Back is the app's
    // too, next.
    let slow = Request::get("https://example.test/slow.bin").save_to("/slow.bin");
    check(13, slow == Err(Error::Cancelled))?;
    check(26, ev_type(dsn_wait_event()) == DSN_EV_BACK)?;

    // 14-16: a PNG made a BMP in the cache and drawn at 10,20 in strips (the
    // trace shows them); what `image::draw` cannot draw.
    let bmp = files::cache("cover.bmp").map_err(|_| 14)?;
    check(14, dsn_image_convert(b"/cover.png", &bmp, 90) == 0)?;
    check(15, image::draw(&bmp, 10, 20) == Ok(()))?;
    check(16, image::draw("/missing.bmp", 0, 0) == Err(Error::Io))?;
    check(16, image::draw("/cover.png", 0, 0) == Err(Error::Format))?;

    // 17-25: a bounded cache.
    caches()?;

    // 26: last, a touch panel (see above).
    require(Need::Touch);
    Ok(())
}

/// Puts `key` in `cache` and writes its file.
fn cached(cache: &files::Cache, key: &str) -> bool {
    cache
        .put(key)
        .is_ok_and(|path| dsn_fs_write(&path, key.as_bytes()) == 0)
}

fn caches() -> Result<(), i32> {
    let three = files::Cache::new("pics", 3);
    let hit = |key: &str| three.get(key).is_some();
    // 17-18: a damaged index is an empty cache (and starts each run afresh);
    // a key put is a hit, in slot 0.
    check(
        17,
        dsn_fs_write(b"/app/cache-pics.index", b"x") == 0 && !hit("a"),
    )?;
    check(
        18,
        cached(&three, "a") && three.get("a").as_deref() == Some(b"/app/cache-pics-0"),
    )?;
    // 19: filled, "a" used again, then "d": "b", the least recently used, makes room.
    check(19, cached(&three, "b") && cached(&three, "c") && hit("a"))?;
    let room = three.put("d").map_err(|_| 19)?;
    check(
        19,
        *room == *b"/app/cache-pics-1" && dsn_fs_write(&room, b"d") == 0,
    )?;
    check(19, !hit("b") && hit("a") && hit("c") && hit("d"))?;
    // 20: many more keys, never more files than slots.
    for key in ["k0", "k1", "k2", "k3", "k4", "k5", "k6", "k7", "k8", "k9"] {
        check(20, cached(&three, key))?;
    }
    let mut listing = [0u8; 512];
    let listed = usize::try_from(dsn_fs_list(b"/app", &mut listing)).map_err(|_| 20)?;
    let files = listing[..listed]
        .split(|byte| *byte == b'\n')
        .filter(|name| name.starts_with(b"cache-pics-"))
        .count();
    check(
        20,
        files == 3 && hit("k9") && hit("k8") && hit("k7") && !hit("k6"),
    )?;
    // 21: a slot file deleted by hand is a miss, and its slot free again:
    // the next key takes it and evicts nothing.
    let gone = three.get("k8").ok_or(21)?;
    check(21, dsn_fs_delete(&gone) == 0 && !hit("k8"))?;
    check(21, cached(&three, "e") && hit("k9") && hit("k7"))?;
    // 22: remove, the key and its file.
    let removed = three.get("e").ok_or(22)?;
    three.remove("e");
    check(
        22,
        !hit("e") && dsn_fs_read(&removed, &mut listing) == DSN_ERR_IO,
    )?;
    // 23: fewer slots, the keys in slots past them go, with their files.
    check(23, dsn_fs_write(b"/app/cache-pics.index", b"\x01") == 0)?;
    check(
        23,
        cached(&three, "a") && cached(&three, "b") && cached(&three, "c"),
    )?;
    let two = files::Cache::new("pics", 2);
    let third = three.get("c").ok_or(23)?;
    check(
        23,
        two.get("c").is_none() && two.get("a").is_some() && two.get("b").is_some(),
    )?;
    check(23, dsn_fs_read(&third, &mut listing) == DSN_ERR_IO)?;
    check(
        23,
        cached(&two, "d") && two.get("a").is_none() && two.get("d").is_some(),
    )?;
    // 24: names refused as files::cache's.
    check(
        24,
        files::Cache::new("", 3).put("a").err() == Some(Error::Invalid),
    )?;
    check(24, files::Cache::new("a/b", 3).get("a").is_none())?;
    // 25: the slot count taken as 1 to 64.
    let one = files::Cache::new("one", 0);
    check(
        25,
        cached(&one, "a") && cached(&one, "b") && one.get("a").is_none(),
    )?;
    check(25, one.get("b").as_deref() == Some(b"/app/cache-one-0"))?;
    check(25, cached(&files::Cache::new("wide", 99), "a"))
}

fn run() -> i32 {
    match checks() {
        Ok(()) => 0,
        Err(number) => number,
    }
}

dessen::main!(run);

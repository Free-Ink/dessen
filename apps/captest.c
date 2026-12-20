// Exercises the capability calls from inside the VM against the desktop
// services, and the SDK layer's paths, bounded cache, dsn_require and dsn_panic. Returns the
// number of the first failed check; on a pass it waits for an event (the
// runner then ends with 0), and a Back panics. `make test` runs it with a tmp
// fs root holding the app's folder, /app.
#include "dessen.h"

static int eq(const unsigned char *a, const unsigned char *b, int n) {
  for (int i = 0; i < n; i++)
    if (a[i] != b[i]) return 0;
  return 1;
}
static void fill(unsigned char *p, int n, unsigned seed) {
  for (int i = 0; i < n; i++) p[i] = (unsigned char)(seed * 1103515245u + i * 12345u + 7u);
}

#define CHECK(n, cond) \
  if (!(cond)) return n

static int same(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return *a == *b;
}
// Puts key in the cache "pics" of `slots` and writes its file: the path's length.
static int cached(int slots, const char *key, char *path) {
  int n = dsn_cache_put("pics", slots, key, path, 64);
  return n > 0 && dsn_fs_write(path, n, key, dsn__len(key)) == 0 ? n : -1;
}
static int hit(int slots, const char *key) {
  char path[64];
  return dsn_cache_get("pics", slots, key, path, sizeof path) > 0;
}
// The bounded cache (the SDK layer), in /app: the first failed check, or 0.
static int cache_checks(void) {
  char path[64], listing[512];
  // A damaged index is an empty cache (and starts each run afresh).
  CHECK(60, dsn_fs_write("/app/cache-pics.index", 21, "x", 1) == 0);
  CHECK(61, dsn_cache_get("pics", 3, "a", path, sizeof path) == 0);
  CHECK(62, cached(3, "a", path) == 17 && same(path, "/app/cache-pics-0"));
  CHECK(63, dsn_cache_get("pics", 3, "a", path, sizeof path) == 17 && same(path, "/app/cache-pics-0"));
  // Filled, "a" used again, then "d": "b", the least recently used, makes room.
  CHECK(64, cached(3, "b", path) > 0 && cached(3, "c", path) > 0 && hit(3, "a"));
  CHECK(65, cached(3, "d", path) > 0 && same(path, "/app/cache-pics-1"));
  CHECK(66, !hit(3, "b") && hit(3, "a") && hit(3, "c") && hit(3, "d"));
  // Many more keys: never more files than slots.
  for (char key[] = "k0"; key[1] <= '9'; key[1]++) CHECK(67, cached(3, key, path) > 0);
  int n = dsn_fs_list("/app", 4, listing, sizeof listing - 1), files = 0;
  CHECK(68, n > 0);
  listing[n] = 0;
  for (const char *line = listing; *line;) {
    int i = 0;
    while ("cache-pics-"[i] && line[i] == "cache-pics-"[i]) i++;
    files += !"cache-pics-"[i];
    while (*line && *line++ != '\n') {}
  }
  CHECK(69, files == 3 && hit(3, "k9") && hit(3, "k8") && hit(3, "k7") && !hit(3, "k6"));
  // A slot file deleted by hand is a miss, and its slot is free again: the
  // next key takes it and evicts nothing.
  CHECK(70, dsn_cache_get("pics", 3, "k8", path, sizeof path) == 17 && dsn_fs_delete(path, 17) == 0);
  CHECK(71, !hit(3, "k8") && cached(3, "e", path) > 0 && hit(3, "k9") && hit(3, "k7"));
  // remove: the key and its file go.
  CHECK(72, dsn_cache_get("pics", 3, "e", path, sizeof path) == 17 && dsn_cache_remove("pics", 3, "e", listing, sizeof listing) == 0);
  CHECK(73, !hit(3, "e") && dsn_fs_read(path, 17, listing, sizeof listing) == DSN_ERR_IO);
  // A short index is empty too.
  CHECK(74, dsn_fs_write("/app/cache-pics.index", 21, "\1\1\1", 3) == 0 && !hit(3, "k9"));
  // Fewer slots: the keys in slots past them go, with their files.
  CHECK(75, cached(3, "a", path) > 0 && cached(3, "b", path) > 0 && cached(3, "c", path) == 17 && same(path, "/app/cache-pics-2"));
  CHECK(76, !hit(2, "c") && hit(2, "a") && hit(2, "b") && dsn_fs_read(path, 17, listing, sizeof listing) == DSN_ERR_IO);
  CHECK(77, cached(2, "d", path) > 0 && !hit(2, "a") && hit(2, "b") && hit(2, "d"));
  // An index holding a key twice (damaged) keeps its last entry, as the Rust
  // layer does: a hit is that entry's file, and once removed, the key is gone.
  unsigned char twice[] = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
  unsigned hash = 0x811c9dc5u;
  for (const char *k = "z"; *k; k++) hash = (hash ^ (unsigned char)*k) * 0x01000193u;
  for (int i = 0; i < 4; i++) twice[1 + i] = twice[6 + i] = (unsigned char)(hash >> 8 * i);
  CHECK(84, dsn_fs_write("/app/cache-pics.index", 21, twice, sizeof twice) == 0);
  CHECK(85, dsn_fs_write("/app/cache-pics-0", 17, "0", 1) == 0 && dsn_fs_write("/app/cache-pics-1", 17, "1", 1) == 0);
  CHECK(86, dsn_cache_get("pics", 3, "z", path, sizeof path) == 17 && same(path, "/app/cache-pics-1"));
  CHECK(87, dsn_cache_remove("pics", 3, "z", listing, sizeof listing) == 0 && !hit(3, "z"));
  // Names refused as dsn_cache_path's; the slot count taken as 1 to 64.
  CHECK(78, dsn_cache_get("", 3, "a", path, sizeof path) == DSN_ERR_INVALID);
  CHECK(79, dsn_cache_put("a/b", 3, "a", path, sizeof path) == DSN_ERR_INVALID);
  CHECK(80, dsn_cache_put("pics", 3, "a", path, 16) == DSN_ERR_TOO_BIG);
  CHECK(81, dsn_cache_put("wide", 99, "a", path, sizeof path) > 0 && dsn_cache_put("one", 0, "a", path, sizeof path) > 0);
  CHECK(82, dsn_cache_put("one", 0, "b", path, sizeof path) == 16 && same(path, "/app/cache-one-0"));
  CHECK(83, dsn_cache_get("one", 1, "a", path, sizeof path) == 0);
  return 0;
}

int main(void) {
  // --- what the board must have (the SDK layer): keys and PSRAM. The suite
  // runs it with DESSEN_PSRAM=1, then without, where it must end with 103.
  dsn_require(DSN_NEED_BUTTONS | DSN_NEED_PSRAM);

  // --- core ---
  CHECK(1, dsn_time() > 1000000000u);               // a real clock, past 2001
  unsigned char r1[16], r2[16];
  CHECK(2, dsn_random_bytes(r1, 16) == 16 && dsn_random_bytes(r2, 16) == 16);
  CHECK(3, !eq(r1, r2, 16));                         // two draws differ
  char id[80];
  CHECK(4, dsn_device_id(id, sizeof id) == 64);

  // --- UI language (BCP47 code); the host default is "en" ---
  char loc[8];
  CHECK(40, dsn_locale(loc, sizeof loc) == 2 && loc[0] == 'e' && loc[1] == 'n');

  // --- storage round-trip ---
  unsigned char payload[40];
  fill(payload, sizeof payload, 9);
  CHECK(5, dsn_fs_write("/captest.bin", 12, payload, sizeof payload) == 0);
  unsigned char back[64];
  CHECK(6, dsn_fs_read("/captest.bin", 12, back, sizeof back) == (int)sizeof payload);
  CHECK(7, eq(payload, back, sizeof payload));
  char listing[256];
  int ln = dsn_fs_list("/", 1, listing, sizeof listing);
  CHECK(8, ln > 0);
  CHECK(49, dsn_fs_append("/captest.bin", 12, payload, 4) == 0);
  CHECK(50, dsn_fs_read("/captest.bin", 12, back, sizeof back) == (int)sizeof payload + 4 && eq(payload, back + sizeof payload, 4));
  CHECK(51, dsn_fs_append("/../escape", 10, payload, 4) == DSN_ERR_INVALID);
  CHECK(52, dsn_fs_rename("/captest.bin", 12, "/Captest.BIN", 12) == DSN_ERR_IO);
  CHECK(53, dsn_fs_rename("/captest.bin", 12, "/../escape", 10) == DSN_ERR_INVALID);
  CHECK(54, dsn_fs_rename("/captest.bin", 12, "/captest2.bin", 13) == 0 && dsn_fs_rename("/captest2.bin", 13, "/captest.bin", 12) == 0);
  CHECK(9, dsn_fs_delete("/captest.bin", 12) == 0);
  CHECK(10, dsn_fs_read("/captest.bin", 12, back, sizeof back) == DSN_ERR_IO);
  CHECK(11, dsn_fs_read("/../escape", 10, back, sizeof back) == DSN_ERR_INVALID); // path rules

  // --- the app's own files (the SDK layer), flat in its folder: /app here ---
  char path[32];
  CHECK(41, dsn_config_path("settings", path, sizeof path) == 13 && eq((const unsigned char *)path, (const unsigned char *)"/app/settings", 14));
  CHECK(42, dsn_cache_path("cover.png", path, sizeof path) == 20 && eq((const unsigned char *)path, (const unsigned char *)"/app/cache-cover.png", 21));
  CHECK(43, dsn_config_path("", path, sizeof path) == DSN_ERR_INVALID);
  CHECK(44, dsn_cache_path("a/b", path, sizeof path) == DSN_ERR_INVALID);
  CHECK(45, dsn_config_path("settings", path, 13) == DSN_ERR_TOO_BIG);  // the NUL too
  CHECK(46, dsn_config_path("settings", path, 14) == 13);
  CHECK(47, dsn_fs_write(path, 13, payload, 4) == 0 && dsn_fs_read(path, 13, back, sizeof back) == 4);
  CHECK(48, dsn_fs_delete(path, 13) == 0);
  int failed = cache_checks();
  if (failed) return failed;

  // --- hash: SHA-256("abc") known answer ---
  static const unsigned char abc_sha256[32] = {
      0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
      0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
  unsigned char digest[32];
  CHECK(12, dsn_hash(DSN_HASH_SHA256, "abc", 3, digest, 32) == 32);
  CHECK(13, eq(digest, abc_sha256, 32));

  // --- AES-128-CBC round-trip, padded and raw ---
  unsigned char keyiv[32];
  fill(keyiv, 32, 3);
  unsigned char msg[20], ct[64], pt[64];
  fill(msg, sizeof msg, 5);
  int cl = dsn_aes_cbc(DSN_AES_ENCRYPT, keyiv, 32, msg, sizeof msg, ct, sizeof ct);
  CHECK(14, cl == 32);                               // 20 bytes -> 2 padded blocks
  CHECK(15, dsn_aes_cbc(DSN_AES_DECRYPT, keyiv, 32, ct, cl, pt, sizeof pt) == (int)sizeof msg);
  CHECK(16, eq(msg, pt, sizeof msg));
  unsigned char block[16];
  fill(block, 16, 8);
  cl = dsn_aes_cbc(DSN_AES_ENCRYPT | DSN_AES_NOPAD, keyiv, 32, block, 16, ct, sizeof ct);
  CHECK(17, cl == 16);                               // no padding added
  CHECK(18, dsn_aes_cbc(DSN_AES_DECRYPT | DSN_AES_NOPAD, keyiv, 32, ct, 16, pt, sizeof pt) == 16);
  CHECK(19, eq(block, pt, 16));

  // --- RSA keygen -> encrypt -> decrypt round-trip ---
  unsigned char pub[640], priv[1400];
  int kg = dsn_rsa_keygen(1024, pub, sizeof pub, priv, sizeof priv);
  CHECK(20, kg > 0);
  int publen = kg >> 16, privlen = kg & 0xffff;
  CHECK(21, publen > 0 && privlen > 0);
  unsigned char secret[16], enc[128], dec[128];
  fill(secret, 16, 11);
  CHECK(22, dsn_rsa_encrypt(pub, publen, secret, 16, enc, sizeof enc) == 128); // 1024-bit modulus
  CHECK(23, dsn_rsa_decrypt(DSN_RSA_PKCS1, priv, privlen, enc, 128, dec, sizeof dec) == 16);
  CHECK(24, eq(secret, dec, 16));
  // raw decrypt returns the PKCS#1 v1.5 type-2 block the app can unpad itself
  unsigned char raw[128];
  CHECK(25, dsn_rsa_decrypt(DSN_RSA_RAW, priv, privlen, enc, 128, raw, sizeof raw) == 128);
  CHECK(26, raw[0] == 0 && raw[1] == 2 && raw[128 - 17] == 0);
  CHECK(27, eq(raw + 128 - 16, secret, 16));
  // sign a digest -> modulus-size signature
  unsigned char sig[128];
  CHECK(28, dsn_rsa_sign(DSN_HASH_SHA256, priv, privlen, digest, 32, sig, sizeof sig) == 128);

  // --- board services ---
  CHECK(29, dsn_backlight(60, 40) == 0);
  CHECK(30, dsn_battery() >= 0 && (dsn_battery() & 0xff) <= 100);
  CHECK(31, dsn_haptic(50, 200) == 0);
  unsigned char xyz[6];
  CHECK(32, dsn_accel(xyz, 6) == 6);

  // --- keystore ---
  CHECK(33, dsn_keystore("/book.epub", 10, secret, 16, 0) == 0);

  // All passed. A Back now panics, through the SDK layer's dsn_panic: exit
  // 112, with the text in /app/crash_report.txt. Without input the run ends here.
  if (DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK) dsn_panic("captest stopped", 15);
  return 0;
}

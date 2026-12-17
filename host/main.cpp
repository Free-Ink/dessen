// Desktop runner for dessen apps: `dessen app.bin`. It uses the same FreeInk
// binding as the firmware, with a draw target that prints each call. Keys on
// stdin stand in for buttons: c confirm, C confirm held, b back, p prev, n next. Exits with
// the app's exit code, or 101 on a memory fault, 102 on an illegal instruction
// and 103 (DSN_EXIT_NEEDS) when the board cannot drive the app (its
// manifest's "requires").
//
// The board has buttons and no touch, unless DESSEN_BOARD says touch, buttons
// or both, and no PSRAM, unless DESSEN_PSRAM is set; DESSEN_SCREEN=<w>x<h>
// sets the panel (800x480). `t<x>,<y>;` on
// stdin taps there (Back, as `b`, inside the app's dsn_back_button rect,
// also while a download keeps it parked), `T<x>,<y>;` long-presses there,
// and ^ v < > swipe up, down, left and right. The app's folder (/app) is
// made under DESSEN_FS_ROOT.
//
// DESSEN_FS_ROOT=<dir> is the app's storage, and holds what the firmware
// would give it: <dir>/.dessen/shelf.tsv, when there is one, is the shelf in
// place of the runner's three books (DesktopServices::readHostData).
//
// Measuring: DESSEN_COVERS=1 makes full-size covers, and DESSEN_PAINT="<heap
// start> <heap length> <stack start>" fills the heap arena and the stack area
// with a pattern before the run and prints their high-water marks after it
// (tools/peaks.sh reads the addresses from the ELF). The manifest is
// DESSEN_MANIFEST, else a manifest.json beside the image (the SD-card layout);
// without one, the app runs on any board.
//
// The screen tests run the same session (Session.cpp) inside the Dessen CLI's
// dsn, which compiles these sources into itself.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include "Session.h"
#include "Version.h"

int main(int argc, char** argv) {
  if (argc >= 2 && !strcmp(argv[1], "--version")) return printf("dessen %s\n", DESSEN_RUNNER_VERSION), 0;
  if (argc != 2) return fprintf(stderr, "usage: %s app.bin\n", argv[0]), 2;

  dessen::RunConfig config;
  config.image = argv[1];
  if (const char* size = getenv("DESSEN_SCREEN"))
    if (sscanf(size, "%hdx%hd", &config.width, &config.height) != 2 || config.width <= 0 || config.height <= 0)
      return fprintf(stderr, "DESSEN_SCREEN is <width>x<height>\n"), 2;
  if (const char* board = getenv("DESSEN_BOARD")) {
    if (strcmp(board, "touch") && strcmp(board, "buttons") && strcmp(board, "both"))
      return fprintf(stderr, "DESSEN_BOARD is touch, buttons or both\n"), 2;
    config.hasTouch = strcmp(board, "buttons") != 0;
    config.hasButtons = strcmp(board, "touch") != 0;
  }
  if (const char* manifest = getenv("DESSEN_MANIFEST")) config.manifest = manifest;
  config.psram = getenv("DESSEN_PSRAM") != nullptr;
  // DESSEN_SEED=<n>: the binding's own xorshift from seed n, so a run is the
  // same every time; otherwise the OS's randomness.
  if (const char* s = getenv("DESSEN_SEED")) config.seed = static_cast<uint32_t>(strtoul(s, nullptr, 0));
  // Capability services: storage enabled by DESSEN_FS_ROOT, network
  // from DESSEN_NET_ROOT fixtures when set, crypto via libcrypto.
  if (const char* fs = getenv("DESSEN_FS_ROOT")) config.fsRoot = fs;
  if (const char* net = getenv("DESSEN_NET_ROOT")) config.netRoot = net;
  // DESSEN_HINTS=1: draw button hints, as a buttons-only board does.
  config.hints = getenv("DESSEN_HINTS") != nullptr;
  config.covers = getenv("DESSEN_COVERS") != nullptr;
  // DESSEN_TRACE=detail: every argument of every draw call.
  config.detail = getenv("DESSEN_TRACE") && !strcmp(getenv("DESSEN_TRACE"), "detail");
  // DESSEN_SNAPSHOT=<file.png>: draw through FreeInk's framebuffer target as
  // well, measure text with its fonts, and write the last refreshed frame to
  // the file (host/Snapshot.h). In detail, the fonts' line heights come first.
  const char* snapshotPath = getenv("DESSEN_SNAPSHOT");
  config.snapshot = snapshotPath != nullptr;

  dessen::Session session(config);
  if (const int status = session.start()) return fprintf(stderr, "%s\n", session.error().c_str()), status;

  uint32_t heapStart = 0, heapLen = 0, stackStart = 0;
  const bool paint = getenv("DESSEN_PAINT") && sscanf(getenv("DESSEN_PAINT"), "%u %u %u", &heapStart, &heapLen, &stackStart) == 3;
  const uint32_t top = session.host().vm().mem_size;
  if (paint && (heapStart > top || heapLen > top - heapStart || stackStart > top))
    return fprintf(stderr, "DESSEN_PAINT is outside the app's memory\n"), 2;
  uint8_t* mem = session.memory();
  if (paint) memset(mem + heapStart, 0xa5, heapLen), memset(mem + stackStart, 0xa5, top - stackStart);

  const clock_t t0 = clock();
  session.run();
  const double secs = static_cast<double>(clock() - t0) / CLOCKS_PER_SEC;
  fflush(stdout);
  if (session.snapshot() && !session.snapshot()->write(snapshotPath))
    fprintf(stderr, "no snapshot written to %s\n", snapshotPath);
  fprintf(stderr, "%llu instructions, %.3fs\n", static_cast<unsigned long long>(session.host().vm().icount), secs);

  if (paint) {
    uint32_t heapTop = heapStart + heapLen;
    while (heapTop > heapStart && mem[heapTop - 1] == 0xa5) --heapTop;
    uint32_t stackLow = stackStart;
    while (stackLow < top && mem[stackLow] == 0xa5) ++stackLow;
    fprintf(stderr, "MEASURE heap %u stack %u free %u\n", heapTop - heapStart, top - stackLow, stackLow - stackStart);
  }
  if (!session.error().empty()) fprintf(stderr, "%s\n", session.error().c_str());
  return session.status();
}

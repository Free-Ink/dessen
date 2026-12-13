// dsn_image_draw on the desktop: a JPEG or PNG file's bytes, decoded (by
// stb_image, host/stb_image.h), fitted to a box and dithered to 1 bit the way
// the firmware's converters do it, so a screen test shows what a device shows.
// docs/renderer-differences.md says where the two still differ.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace dessen {

// `file` holds the whole file. Writes rows of (w + 7) / 8 bytes, a set bit
// ink, into `out` and returns w << 16 | h; or DSN_ERR_FORMAT (not a JPEG or
// PNG this host reads, or larger than 2048 x 3072), DSN_ERR_TOO_BIG (`cap` is
// too small; nothing written). `maxW` and `maxH` are 1..DSN_IMAGE_BOX_MAX.
int decodeImage(const uint8_t* file, size_t size, uint32_t maxW, uint32_t maxH, uint8_t* out, uint32_t cap);

}  // namespace dessen

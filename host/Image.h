// image_convert on the desktop: a JPEG or PNG file made the 1-bit BMP
// CrossPoint's cover converter writes (Txt::convertCoverImageToBmp), decoded
// by stb_image (host/stb_image.h) and scaled and dithered the way the
// firmware does it, so a screen test shows what a device shows.
// docs/renderer-differences.md says where the two still differ.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace dessen {

// `file` holds the whole file; `png` says its name ends in .png (else .jpg or
// .jpeg): the converter picks its decoder by the name. The BMP, its rows
// top-down, `height` (2 to 2,048) tall or more, its width so that it covers
// 0.6 x `height`, goes into `bmp`. 0; DSN_ERR_FORMAT for a file that is not
// a JPEG or PNG (as named) the firmware reads, or larger than 2048 x 3072;
// DSN_ERR_INVALID for a height out of range.
int convertImage(const uint8_t* file, size_t size, bool png, uint32_t height, std::vector<uint8_t>& bmp);

}  // namespace dessen

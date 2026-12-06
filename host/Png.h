// The PNGs the desktop runner writes: the 1-bit gray screen pictures
// (DESSEN_SNAPSHOT, the screen tests' pictures, in dsn). Png.cpp is the one file that needs
// zlib.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dessen::png {

using Bytes = std::vector<uint8_t>;

// A 1-bit gray PNG of `height` rows of `rowBytes` packed pixels, the leftmost
// pixel the highest bit and a set bit white, as FreeInk's framebuffer holds it.
Bytes encodeGray1(const uint8_t* rows, int width, int height, int rowBytes);

bool writeFile(const std::string& path, const Bytes& data);

}  // namespace dessen::png

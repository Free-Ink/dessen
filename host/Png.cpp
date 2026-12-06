#include "Png.h"

#include <zlib.h>

#include <cstdio>

namespace dessen::png {
namespace {

void be32(Bytes& out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

void chunk(Bytes& out, const char* type, const uint8_t* data, size_t len) {
  be32(out, static_cast<uint32_t>(len));
  out.insert(out.end(), type, type + 4);
  if (len) out.insert(out.end(), data, data + len);
  uLong crc = crc32(0, reinterpret_cast<const Bytef*>(type), 4);
  if (len) crc = crc32(crc, data, static_cast<uInt>(len));
  be32(out, static_cast<uint32_t>(crc));
}

// Filter-free scanlines (each row prefixed with 0) packed at zlib's level 9.
Bytes encode(const Bytes& raw, int width, int height, uint8_t depth, uint8_t color) {
  uLongf packedLen = compressBound(raw.size());
  Bytes packed(packedLen);
  if (compress2(packed.data(), &packedLen, raw.data(), raw.size(), 9) != Z_OK) return {};
  packed.resize(packedLen);
  Bytes out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  Bytes header;
  be32(header, static_cast<uint32_t>(width));
  be32(header, static_cast<uint32_t>(height));
  header.insert(header.end(), {depth, color, 0, 0, 0});
  chunk(out, "IHDR", header.data(), header.size());
  chunk(out, "IDAT", packed.data(), packed.size());
  chunk(out, "IEND", nullptr, 0);
  return out;
}

}  // namespace

Bytes encodeGray1(const uint8_t* rows, int width, int height, int rowBytes) {
  Bytes raw;
  raw.reserve(static_cast<size_t>(rowBytes + 1) * height);
  for (int y = 0; y < height; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rows + static_cast<size_t>(y) * rowBytes, rows + static_cast<size_t>(y + 1) * rowBytes);
  }
  return encode(raw, width, height, 1, 0);
}

bool writeFile(const std::string& path, const Bytes& data) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return false;
  const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  return fclose(f) == 0 && ok;
}

}  // namespace dessen::png

// image_convert's desktop converter (host/Image.h). stb_image reads the file;
// the rest follows CrossPoint's Txt::convertCoverImageToBmp, JpegToBmpConverter
// and PngToBmpConverter step for step, so a screen test draws what a device
// draws: the same grey, the same size, the same box filter (GrayRowScaler),
// the same Atkinson dither (Atkinson1BitDitherer) and the same BMP
// (BmpStreamWriter), and for a progressive JPEG the device's eighth-size
// decode, smoothed back up when the picture is larger.
#include "Image.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include "../sdk/dessen_abi.h"

// Only what this needs: JPEG and PNG from memory. No SIMD, whose IDCT may
// round differently from CPU to CPU, as the goldens are shared between them.
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_FAILURE_STRINGS
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-value"
#endif
#include "stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dessen {
namespace {

// The firmware's converters refuse anything larger.
constexpr int kSourceMaxW = 2048;
constexpr int kSourceMaxH = 3072;

bool isPng(const uint8_t* file, size_t size) {
  static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  return size >= sizeof kSignature && memcmp(file, kSignature, sizeof kSignature) == 0;
}

bool isJpeg(const uint8_t* file, size_t size) {
  return size >= 3 && file[0] == 0xff && file[1] == 0xd8 && file[2] == 0xff;
}

// A progressive frame header (SOF2, or its arithmetic and differential
// kin) before the first scan.
bool progressiveJpeg(const uint8_t* file, size_t size) {
  size_t at = 2;
  while (at + 4 <= size) {
    if (file[at] != 0xff) return false;
    const uint8_t marker = file[at + 1];
    if (marker == 0xff) {  // fill byte
      at++;
      continue;
    }
    if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc)
      return marker == 0xc2 || marker == 0xc6 || marker == 0xca || marker == 0xce;
    if (marker == 0xda || marker == 0xd9) return false;
    if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) {  // no length
      at += 2;
      continue;
    }
    at += 2 + (static_cast<size_t>(file[at + 2]) << 8 | file[at + 3]);
  }
  return false;
}

// calculateBmpOutputSize, in float as the firmware computes it, so the sizes
// match to the pixel.
void outputSize(int sw, int sh, int tw, int th, bool crop, int& ow, int& oh) {
  ow = sw;
  oh = sh;
  if (sw == tw && sh == th) return;
  const float scaleW = static_cast<float>(tw) / sw;
  const float scaleH = static_cast<float>(th) / sh;
  const float scale = crop ? std::max(scaleW, scaleH) : std::min(scaleW, scaleH);
  ow = std::max(1, static_cast<int>(sw * scale));
  oh = std::max(1, static_cast<int>(sh * scale));
}

// BmpStreamWriter's 1-bit rows through Atkinson1BitDitherer, top-down, each
// padded to 4 bytes, a set bit white (palette entry 1), into the BMP's pixels.
class Bits {
 public:
  Bits(uint8_t* out, int width, int height)
      : out_(out), width_(width), height_(height), stride_((static_cast<size_t>(width) + 31) / 32 * 4),
        errors_(3 * (static_cast<size_t>(width) + 4)) {
    rows_[0] = errors_.data();
    rows_[1] = rows_[0] + width + 4;
    rows_[2] = rows_[1] + width + 4;
  }
  int width() const { return width_; }
  int height() const { return height_; }

  void row(const uint8_t* gray, int y) {
    if (y < 0 || y >= height_) return;
    uint8_t* line = out_ + static_cast<size_t>(y) * stride_;
    memset(line, 0, stride_);
    int16_t* now = rows_[0];
    int16_t* next = rows_[1];
    int16_t* after = rows_[2];
    for (int x = 0; x < width_; x++) {
      const int adjusted = std::clamp(gray[x] + now[x + 2], 0, 255);
      const bool white = adjusted >= 128;
      const int error = (adjusted - (white ? 255 : 0)) >> 3;  // 1/8 to six neighbours
      now[x + 3] = static_cast<int16_t>(now[x + 3] + error);
      now[x + 4] = static_cast<int16_t>(now[x + 4] + error);
      next[x + 1] = static_cast<int16_t>(next[x + 1] + error);
      next[x + 2] = static_cast<int16_t>(next[x + 2] + error);
      next[x + 3] = static_cast<int16_t>(next[x + 3] + error);
      after[x + 2] = static_cast<int16_t>(after[x + 2] + error);
      if (white) line[x >> 3] |= static_cast<uint8_t>(0x80 >> (x & 7));
    }
    rows_[0] = next;
    rows_[1] = after;
    rows_[2] = now;
    std::fill(now, now + width_ + 4, int16_t{0});
  }

 private:
  uint8_t* out_;
  int width_, height_;
  size_t stride_;
  std::vector<int16_t> errors_;
  int16_t* rows_[3];
};

// GrayRowScaler: each output pixel the mean of the source pixels it covers,
// a source row at a time; rows are repeated when it scales up.
class BoxScaler {
 public:
  BoxScaler(int sourceWidth, int sourceHeight, Bits& bits)
      : bits_(bits), sourceWidth_(sourceWidth), same_(sourceWidth == bits.width() && sourceHeight == bits.height()) {
    if (same_) return;
    scaleX_ = (static_cast<uint32_t>(sourceWidth) << 16) / static_cast<uint32_t>(bits.width());
    scaleY_ = (static_cast<uint32_t>(sourceHeight) << 16) / static_cast<uint32_t>(bits.height());
    nextBoundary_ = scaleY_;
    sums_.assign(static_cast<size_t>(bits.width()), 0);
    row_.assign(static_cast<size_t>(bits.width()), 0);
  }

  void feed(const uint8_t* source, int sourceY) {
    if (same_) return bits_.row(source, sourceY);
    const int width = bits_.width();
    for (int x = 0; x < width; x++) {
      const auto [start, end] = span(x);
      for (int sx = start; sx < end; sx++) sums_[x] += source[sx];
    }
    rows_++;
    const uint32_t boundary = static_cast<uint32_t>(sourceY + 1) << 16;
    while (boundary >= nextBoundary_ && outY_ < bits_.height()) {
      for (int x = 0; x < width; x++) {
        const auto [start, end] = span(x);
        row_[x] = static_cast<uint8_t>(sums_[x] / static_cast<uint32_t>((end - start) * rows_));
      }
      bits_.row(row_.data(), outY_++);
      nextBoundary_ = static_cast<uint32_t>(outY_ + 1) * scaleY_;
      if (boundary >= nextBoundary_) continue;
      std::fill(sums_.begin(), sums_.end(), 0u);
      rows_ = 0;
    }
  }

 private:
  std::pair<int, int> span(int x) const {
    const int start = static_cast<int>((static_cast<uint32_t>(x) * scaleX_) >> 16);
    int end = static_cast<int>((static_cast<uint32_t>(x + 1) * scaleX_) >> 16);
    if (end > sourceWidth_) end = sourceWidth_;
    if (end <= start) end = start + 1;
    return {start, end};
  }

  Bits& bits_;
  int sourceWidth_;
  bool same_;
  uint32_t scaleX_ = 0, scaleY_ = 0, nextBoundary_ = 0;
  int outY_ = 0, rows_ = 0;
  std::vector<uint32_t> sums_;
  std::vector<uint8_t> row_;
};

// The firmware's smoothing for a progressive JPEG decoded smaller than the
// box: bilinear, in 16.16 fixed point, a source row at a time.
class SmoothScaler {
 public:
  SmoothScaler(int sourceWidth, int sourceHeight, Bits& bits)
      : bits_(bits), sourceWidth_(sourceWidth), sourceHeight_(sourceHeight),
        stepX_(step(sourceWidth, bits.width())), stepY_(step(sourceHeight, bits.height())),
        rows_(3 * static_cast<size_t>(bits.width())) {
    previous_ = rows_.data();
    current_ = previous_ + bits.width();
    blended_ = current_ + bits.width();
  }

  void feed(const uint8_t* source, int sourceY) {
    const int width = bits_.width();
    for (int x = 0; x < width; x++) {
      const uint32_t at = position(x, width, sourceWidth_, stepX_);
      const int x0 = static_cast<int>(at >> 16);
      const int x1 = x0 + 1 < sourceWidth_ ? x0 + 1 : x0;
      const uint32_t fraction = at & 0xffff;
      current_[x] = static_cast<uint8_t>((source[x0] * (0x10000 - fraction) + source[x1] * fraction) >> 16);
    }
    if (previousY_ < 0) {
      std::swap(previous_, current_);
      previousY_ = sourceY;
      if (sourceHeight_ <= 1) finish();
      return;
    }
    while (nextY_ < bits_.height()) {
      const uint32_t at = position(nextY_, bits_.height(), sourceHeight_, stepY_);
      const int y0 = static_cast<int>(at >> 16);
      const int y1 = y0 + 1 < sourceHeight_ ? y0 + 1 : y0;
      if (y1 > sourceY) break;
      const uint8_t* top = y0 == sourceY ? current_ : previous_;
      const uint8_t* bottom = y1 == sourceY ? current_ : previous_;
      const uint32_t fraction = at & 0xffff;
      for (int x = 0; x < width; x++)
        blended_[x] = static_cast<uint8_t>((top[x] * (0x10000 - fraction) + bottom[x] * fraction) >> 16);
      bits_.row(blended_, nextY_++);
    }
    std::swap(previous_, current_);
    previousY_ = sourceY;
  }

  void finish() {
    while (nextY_ < bits_.height()) bits_.row(previous_, nextY_++);
  }

 private:
  static uint32_t step(int source, int out) {
    if (source <= 1 || out <= 1) return 0;
    return (static_cast<uint32_t>(source - 1) << 16) / static_cast<uint32_t>(out - 1);
  }
  static uint32_t position(int index, int out, int source, uint32_t step) {
    if (source <= 1 || out <= 1) return 0;
    if (index >= out - 1) return static_cast<uint32_t>(source - 1) << 16;
    return static_cast<uint32_t>(index) * step;
  }

  Bits& bits_;
  int sourceWidth_, sourceHeight_;
  uint32_t stepX_, stepY_;
  std::vector<uint8_t> rows_;
  uint8_t* previous_;
  uint8_t* current_;
  uint8_t* blended_;
  int previousY_ = -1, nextY_ = 0;
};

// What the device's JPEG decoder hands back for a progressive image: one
// value an 8 x 8 block (its mean), at an eighth of the size.
std::vector<uint8_t> eighthSize(const std::vector<uint8_t>& gray, int width, int height, int& outWidth,
                                int& outHeight) {
  outWidth = (width + 7) >> 3;
  outHeight = (height + 7) >> 3;
  std::vector<uint8_t> small(static_cast<size_t>(outWidth) * outHeight);
  for (int by = 0; by < outHeight; by++)
    for (int bx = 0; bx < outWidth; bx++) {
      uint32_t sum = 0, count = 0;
      for (int y = by * 8; y < std::min(height, by * 8 + 8); y++)
        for (int x = bx * 8; x < std::min(width, bx * 8 + 8); x++, count++)
          sum += gray[static_cast<size_t>(y) * width + x];
      small[static_cast<size_t>(by) * outWidth + bx] = static_cast<uint8_t>((sum + count / 2) / count);
    }
  return small;
}

// The firmware's grey: a JPEG's own luma; a PNG's grey channel, or
// (r + 2g + b) / 4 in its integer form. Alpha is not composited.
std::vector<uint8_t> toGray(const stbi_uc* pixels, int width, int height, int channels) {
  const size_t count = static_cast<size_t>(width) * height;
  std::vector<uint8_t> gray(count);
  for (size_t index = 0; index < count; index++) {
    const stbi_uc* pixel = pixels + index * channels;
    gray[index] = channels < 3 ? pixel[0] : static_cast<uint8_t>((pixel[0] * 25 + pixel[1] * 50 + pixel[2] * 25) / 100);
  }
  return gray;
}


// BmpStreamWriter's header for a 1-bit BMP: 54 bytes, then the palette, black
// then white. The height is negative: the rows run top-down.
void header(std::vector<uint8_t>& bmp, int width, int height) {
  const uint32_t stride = (static_cast<uint32_t>(width) + 31) / 32 * 4;
  const uint32_t pixels = stride * static_cast<uint32_t>(height);
  bmp.assign(62 + static_cast<size_t>(pixels), 0);
  uint8_t* at = bmp.data();
  const auto put = [&at](uint32_t value, int bytes) {
    for (int i = 0; i < bytes; i++) *at++ = static_cast<uint8_t>(value >> (8 * i));
  };
  *at++ = 'B', *at++ = 'M';
  put(62 + pixels, 4), put(0, 4), put(62, 4);
  put(40, 4), put(static_cast<uint32_t>(width), 4), put(static_cast<uint32_t>(-height), 4);
  put(1, 2), put(1, 2), put(0, 4), put(pixels, 4), put(2835, 4), put(2835, 4), put(2, 4), put(2, 4);
  put(0, 4), put(0x00ffffff, 4);
}

}  // namespace

int convertImage(const uint8_t* file, size_t size, bool png, uint32_t height, std::vector<uint8_t>& bmp) {
  if (height < 2 || height > 2048) return DSN_ERR_INVALID;
  // The converter picks its decoder by the name; each reads only its own kind.
  if (png ? !isPng(file, size) : !isJpeg(file, size)) return DSN_ERR_FORMAT;
  if (size > INT_MAX) return DSN_ERR_FORMAT;
  // The firmware reads no interlaced PNG (IHDR's last byte).
  if (png && (size < 29 || memcmp(file + 12, "IHDR", 4) != 0 || file[28] != 0)) return DSN_ERR_FORMAT;
  const int length = static_cast<int>(size);
  int width = 0, tall = 0, channels = 0;
  if (!stbi_info_from_memory(file, length, &width, &tall, &channels) || width <= 0 || tall <= 0 ||
      width > kSourceMaxW || tall > kSourceMaxH)
    return DSN_ERR_FORMAT;
  // Txt::convertCoverImageToBmp's box, 0.6 of the height wide, and the 1-bit
  // converters' crop scale for it: the picture covers the box.
  int outWidth = 0, outHeight = 0;
  outputSize(width, tall, static_cast<int>(height * 0.6), static_cast<int>(height), true, outWidth, outHeight);

  int decodedW = 0, decodedH = 0;
  const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
      stbi_load_from_memory(file, length, &decodedW, &decodedH, &channels, png ? 0 : 1), stbi_image_free);
  if (!pixels || decodedW != width || decodedH != tall) return DSN_ERR_FORMAT;
  std::vector<uint8_t> gray = toGray(pixels.get(), width, tall, png ? channels : 1);
  int grayW = width, grayH = tall;
  const bool progressive = !png && progressiveJpeg(file, size);
  if (progressive) gray = eighthSize(gray, width, tall, grayW, grayH);

  header(bmp, outWidth, outHeight);
  Bits bits(bmp.data() + 62, outWidth, outHeight);
  const bool scaled = grayW != outWidth || grayH != outHeight;
  if (progressive && scaled && grayW <= outWidth && grayH <= outHeight) {
    SmoothScaler smooth(grayW, grayH, bits);
    for (int y = 0; y < grayH; y++) smooth.feed(gray.data() + static_cast<size_t>(y) * grayW, y);
    smooth.finish();
  } else {
    BoxScaler box(grayW, grayH, bits);
    for (int y = 0; y < grayH; y++) box.feed(gray.data() + static_cast<size_t>(y) * grayW, y);
  }
  return 0;
}

}  // namespace dessen

// Where the desktop runner's events come from: stdin as a person types them,
// or text another program appends (dsn's runtime). One format either way: c b p n for the
// keys, C for Confirm held, ^ v < > for swipes, t<x>,<y>; and T<x>,<y>; for a tap and a long press,
// and a line of text for a text prompt.
#pragma once
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace dessen {

class Input {
 public:
  // From `file` (stdin for the runner), or, with none, from appended text.
  explicit Input(FILE* file = nullptr) : file_(file) {}

  void append(const std::string& text) { text_ += text; }

  // The next character, or EOF when there is none (yet).
  int get() {
    if (file_) return getc(file_);
    return pos_ < text_.size() ? static_cast<unsigned char>(text_[pos_++]) : EOF;
  }

  // The "<x>,<y>;" after a t or T, read as scanf("%hd,%hd;") reads it.
  bool point(int16_t& x, int16_t& y) {
    if (file_) return fscanf(file_, "%hd,%hd;", &x, &y) == 2;
    if (!number(x) || pos_ >= text_.size() || text_[pos_] != ',') return false;
    ++pos_;
    if (!number(y)) return false;
    if (pos_ < text_.size() && text_[pos_] == ';') ++pos_;
    return true;
  }

  // A line for a text prompt, as fgets reads it (the newline kept); false at
  // the end, which the prompt takes as Cancel.
  bool line(char* out, uint32_t cap) {
    if (file_) return fgets(out, static_cast<int>(cap), file_) != nullptr;
    if (pos_ >= text_.size() || cap == 0) return false;
    uint32_t n = 0;
    while (pos_ < text_.size() && n + 1 < cap) {
      const char c = text_[pos_++];
      out[n++] = c;
      if (c == '\n') break;
    }
    out[n] = '\0';
    return true;
  }

 private:
  bool number(int16_t& v) {
    while (pos_ < text_.size() && isspace(static_cast<unsigned char>(text_[pos_]))) ++pos_;
    size_t i = pos_;
    if (i < text_.size() && (text_[i] == '-' || text_[i] == '+')) ++i;
    const size_t digits = i;
    long value = 0;
    while (i < text_.size() && isdigit(static_cast<unsigned char>(text_[i]))) value = value * 10 + (text_[i++] - '0');
    if (i == digits) return false;
    v = static_cast<int16_t>(text_[pos_] == '-' ? -value : value);
    pos_ = i;
    return true;
  }

  FILE* file_;
  std::string text_;
  size_t pos_ = 0;
};

}  // namespace dessen

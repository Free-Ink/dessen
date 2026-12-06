// dsn_describe reports on the desktop: checked here, then recorded in the
// trace as one line, which the screen tests (the Dessen CLI's dsn) read back:
//
//     describe 40,100 120x50 button style=prominent state=on | New Shelf
//
// A report is "kind\nlabel\nkey=value\n..." (sdk/dessen_abi.h has the limits).
// In the trace line a value's space, '%' and '|' are written %20, %25, %7C, so
// the line splits cleanly; the label is the rest of the line after " | ".
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "../sdk/dessen_abi.h"

namespace dessen {

struct Report {
  std::string kind, label;
  std::vector<std::pair<std::string, std::string>> props;
};

namespace describe_detail {
inline bool wordChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; }
inline bool word(const std::string& s) {
  if (s.empty() || s.size() > DSN_DESCRIBE_WORD_MAX) return false;
  for (const char c : s)
    if (!wordChar(c)) return false;
  return true;
}
// Printable: no control byte (the label is a line of a report, a value a word of the trace).
inline bool printable(const std::string& s) {
  for (const char c : s)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;
  return true;
}
}  // namespace describe_detail

// False for a report that is too long, has no kind, or a line that is not
// printable, a property that is not key=value, a key twice, too many.
inline bool parseReport(const uint8_t* data, uint32_t len, Report& out) {
  using namespace describe_detail;
  if (!data || len == 0 || len > DSN_DESCRIBE_MAX) return false;
  std::string text(reinterpret_cast<const char*>(data), len);
  if (text.back() == '\n') text.pop_back();  // one closing newline is fine
  std::vector<std::string> lines;
  for (size_t start = 0;;) {
    const size_t nl = text.find('\n', start);
    lines.push_back(text.substr(start, nl == std::string::npos ? nl : nl - start));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  out = Report();
  if (!word(lines[0])) return false;
  out.kind = lines[0];
  if (lines.size() > 1) {
    if (lines[1].size() > DSN_DESCRIBE_LABEL_MAX || !printable(lines[1])) return false;
    out.label = lines[1];
  }
  if (lines.size() > 2 + DSN_DESCRIBE_PROPS_MAX) return false;
  for (size_t i = 2; i < lines.size(); ++i) {
    const size_t eq = lines[i].find('=');
    if (eq == std::string::npos) return false;
    const std::string key = lines[i].substr(0, eq), value = lines[i].substr(eq + 1);
    if (!word(key) || value.size() > DSN_DESCRIBE_VALUE_MAX || !printable(value)) return false;
    for (const auto& p : out.props)
      if (p.first == key) return false;
    out.props.push_back({key, value});
  }
  return true;
}

// The trace line of a report drawn at x,y wxh (panel pixels).
inline std::string reportLine(int x, int y, int w, int h, const Report& r) {
  char head[64];
  snprintf(head, sizeof head, "describe %d,%d %dx%d ", x, y, w, h);
  std::string line = head + r.kind;
  for (const auto& [key, value] : r.props) {
    line += " " + key + "=";
    for (const char c : value) line += c == ' ' ? "%20" : c == '%' ? "%25" : c == '|' ? "%7C" : std::string(1, c);
  }
  return line + " | " + r.label;
}

// A value as the report gave it, from its trace form.
inline std::string unescapeValue(const std::string& v) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '%' && i + 2 < v.size()) {
      const std::string code = v.substr(i + 1, 2);
      if (code == "20" || code == "25" || code == "7C") {
        out += code == "20" ? ' ' : code == "25" ? '%' : '|';
        i += 2;
        continue;
      }
    }
    out += v[i];
  }
  return out;
}

}  // namespace dessen

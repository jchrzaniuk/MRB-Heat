// Zapis wyników jako JSON (format wspólny z tools/atmosframe_oracle.py).
// Tylko do testów i narzędzi (używa std::string).
#ifndef ATMOSFRAME_TOOLS_EMIT_H
#define ATMOSFRAME_TOOLS_EMIT_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace afemit {

inline std::string quote(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"') o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c < 0x20 || c >= 0x7F) o += "?";  // w tych plikach tylko ASCII
    else o += static_cast<char>(c);
  }
  return o + "\"";
}

inline std::string hex(const uint8_t* p, size_t n) {
  static const char d[] = "0123456789abcdef";
  std::string o;
  for (size_t i = 0; i < n; ++i) {
    o += d[p[i] >> 4];
    o += d[p[i] & 15];
  }
  return o;
}

}  // namespace afemit

#endif

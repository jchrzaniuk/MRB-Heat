#include "plumframe/dump.h"

namespace plumframe {

const char kDumpTruncatedMarker[] = "#TRUNCATED";

namespace {
const char kHex[] = "0123456789abcdef";

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
}  // namespace

size_t dump_format_line(char* out, size_t cap, uint32_t t_ms, Status status,
                        const uint8_t* raw, size_t raw_len) {
  char num[10];
  size_t nd = 0;
  uint32_t v = t_ms;
  do {
    num[nd++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  const char* name = status_name(status);
  size_t name_len = 0;
  while (name[name_len] != '\0') ++name_len;
  const size_t need = nd + 1 + name_len + 1 + 2 * raw_len + 1;
  if (need > cap) return 0;
  size_t o = 0;
  while (nd > 0) out[o++] = num[--nd];
  out[o++] = ' ';
  for (size_t i = 0; i < name_len; ++i) out[o++] = name[i];
  out[o++] = ' ';
  for (size_t i = 0; i < raw_len; ++i) {
    out[o++] = kHex[raw[i] >> 4];
    out[o++] = kHex[raw[i] & 0x0F];
  }
  out[o] = '\0';
  return o;
}

size_t dump_format_event(char* out, size_t cap, const Event& ev) {
  return dump_format_line(out, cap, ev.t_ms, ev.status, ev.raw, ev.raw_len);
}

DumpParse dump_parse_line(const char* line, size_t len, DumpRecord* rec,
                          uint8_t* buf, size_t cap) {
  size_t i = 0;
  while (i < len && is_space(line[i])) ++i;
  while (len > i && is_space(line[len - 1])) --len;
  if (i == len) return DumpParse::Skip;
  if (line[i] == '#') {
    static_assert(sizeof(kDumpTruncatedMarker) == kDumpTruncatedMarkerLen + 1, "długość znacznika");
    bool same = len - i == kDumpTruncatedMarkerLen;
    for (size_t k = 0; same && k < kDumpTruncatedMarkerLen; ++k) same = line[i + k] == kDumpTruncatedMarker[k];
    return same ? DumpParse::Truncated : DumpParse::Skip;
  }

  uint64_t t = 0;
  size_t digits = 0;
  while (i < len && line[i] >= '0' && line[i] <= '9') {
    t = t * 10 + static_cast<uint64_t>(line[i] - '0');
    if (t > 0xFFFFFFFFull) return DumpParse::Error;
    ++i;
    ++digits;
  }
  if (digits == 0 || i >= len || !is_space(line[i])) return DumpParse::Error;
  while (i < len && is_space(line[i])) ++i;

  const size_t name_start = i;
  while (i < len && !is_space(line[i])) ++i;
  Status st;
  if (!status_from_name(line + name_start, i - name_start, &st)) return DumpParse::Error;
  while (i < len && is_space(line[i])) ++i;

  const size_t hex_len = len - i;
  if (hex_len % 2 != 0 || hex_len / 2 > cap) return DumpParse::Error;
  for (size_t k = 0; k < hex_len / 2; ++k) {
    const int hi = hex_val(line[i + 2 * k]);
    const int lo = hex_val(line[i + 2 * k + 1]);
    if (hi < 0 || lo < 0) return DumpParse::Error;
    buf[k] = static_cast<uint8_t>((hi << 4) | lo);
  }
  rec->t_ms = static_cast<uint32_t>(t);
  rec->status = st;
  rec->raw_len = hex_len / 2;
  return DumpParse::Record;
}

}  // namespace plumframe

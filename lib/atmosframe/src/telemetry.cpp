// Dekodery telemetrii ATMOSNET. Kod napisany od nowa; zachowanie odpowiada dekoderom
// py-atmos-serial 61c5e27 (telemetry/pipeline.py, decoders/c0_wg.py, c0_reply.py, display.py).
// Sprawdza to wyrocznia (tools/atmosframe_oracle.py, tryb telemetry).
#include "atmosframe/telemetry.h"

#include <cstdlib>
#include <cstring>

namespace atmosframe {

namespace {

const char* const kKeyNames[] = {
    "boiler_temp",       "buffer_temp",        "dhw_temp",          "flue_temp",
    "outdoor_temp",      "outdoor_temp_avg",   "outdoor_temp_min",  "outdoor_temp_max",
    "aux_temp_1",        "aux_temp_2",         "aux_temp_3",        "aux_temp_4",
    "aux_temp_5",        "buffer_bottom_temp", "boiler_return_temp", "solar_return_temp",
    "solar_tank_temp",   "solar_collector_temp", "burner_hours",    "flow_temp",
    "flow_setpoint",     "mixer_position",     "room_temp",         "room_humidity",
    "room_setpoint",     "comfort_setpoint",   "reduced_setpoint",  "boiler_pump",
    "flue_fan",          "burner",             "circuit_pump",      "solar_pump",
};
static_assert(sizeof(kKeyNames) / sizeof(kKeyNames[0]) == kKeyCount, "kKeyNames nie zgadza się z Key");

constexpr uint8_t kDisplayPrefix[4] = {0x08, 0x05, 0x06, 0x10};
constexpr size_t kRecordHeader = 10;  // style, option, group, first, second, title (LE16), size

inline uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

// Odpowiednik pythonowego isspace() dla znaków Latin-1 (str.strip(), \s w re).
inline bool is_space(uint8_t c) {
  return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0;
}
inline bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }

Observation make(Key key, uint8_t channel, double value, uint32_t source) {
  Observation o;
  o.key = key;
  o.channel = channel;
  o.value = value;
  o.source_address = source;
  return o;
}

Observation make_half(Key key, uint8_t channel, uint16_t raw, uint32_t source) {
  return make(key, channel, half_to_quantity(raw), source);
}

// --- zbiory i wsad obserwacji -------------------------------------------------

// Zbiór par (klucz, kanał 0..7).
struct KeySet {
  uint64_t w[(kKeyCount * 8 + 63) / 64] = {};
  static size_t bit(const Observation& o) { return static_cast<size_t>(o.key) * 8 + (o.channel & 7u); }
  void add(const Observation& o) { w[bit(o) / 64] |= uint64_t{1} << (bit(o) % 64); }
  bool has(const Observation& o) const { return (w[bit(o) / 64] >> (bit(o) % 64)) & 1u; }
};

// Obserwacje strony w kolejności pierwszego wystąpienia pary (klucz, kanał); późniejsza
// wartość tej samej pary zastępuje wartość w tym samym miejscu (jak słownik w Pythonie).
struct Batch {
  Observation items[kMaxBatch];
  size_t n = 0;
  void upsert(const Observation& o) {
    for (size_t i = 0; i < n; ++i) {
      if (items[i].key == o.key && items[i].channel == o.channel) {
        items[i] = o;
        return;
      }
    }
    if (n < kMaxBatch) items[n++] = o;  // unikalnych par jest mniej niż kMaxBatch
  }
};

// --- linie wyświetlacza -------------------------------------------------------

struct NumericCaption {
  uint16_t caption;
  Key key;
  uint8_t field;     // indeks pola po "/" (1 = wartość zadana w "bieżąca / zadana")
  uint8_t channel;
};
constexpr NumericCaption kNumeric[] = {
    {1014, Key::OutdoorTemp, 0, 0},      {1016, Key::FlueTemp, 0, 0},
    {1035, Key::BufferBottomTemp, 0, 0}, {1041, Key::SolarReturnTemp, 0, 0},
    {1042, Key::SolarTankTemp, 0, 0},    {1043, Key::SolarCollectorTemp, 0, 0},
    {1052, Key::BufferTemp, 0, 0},       {1080, Key::DhwTemp, 0, 0},
    {1087, Key::FlowTemp, 0, 1},         {1091, Key::BoilerTemp, 0, 0},
    {1092, Key::BoilerReturnTemp, 0, 0}, {1183, Key::OutdoorTempAvg, 1, 0},
    {1270, Key::BurnerHours, 0, 0},      {1283, Key::RoomSetpoint, 1, 1},
    {1313, Key::MixerPosition, 0, 1},    {1321, Key::FlowSetpoint, 1, 1},
};

struct OnOffCaption {
  uint16_t caption;
  Key key;
  uint8_t channel;
};
constexpr OnOffCaption kOnOff[] = {
    {1205, Key::BoilerPump, 0}, {1260, Key::Burner, 0},    {1266, Key::FlueFan, 0},
    {1297, Key::CircuitPump, 1}, {1346, Key::SolarPump, 0},
};
constexpr uint16_t kTxtOff = 2007;
constexpr uint16_t kTxtOn = 2008;

// Kody kanałów pomiarowych 0x0627..0x0632: AF WF SF VF1 VF2 AGF PF VI1..VI5.
constexpr uint16_t kChannelBase = 0x0627;
struct ChannelKey {
  Key key;
  uint8_t channel;
};
constexpr ChannelKey kChannelKeys[12] = {
    {Key::OutdoorTemp, 0}, {Key::BoilerTemp, 0}, {Key::DhwTemp, 0},   {Key::FlowTemp, 1},
    {Key::FlowTemp, 2},    {Key::FlueTemp, 0},   {Key::BufferTemp, 0}, {Key::AuxTemp1, 0},
    {Key::AuxTemp2, 0},    {Key::AuxTemp3, 0},   {Key::AuxTemp4, 0},   {Key::AuxTemp5, 0},
};

// float(match.group().replace(",", ".")) dla pierwszego dopasowania -?\d+([,.]\d+)? w
// części numer `field` tekstu rozdzielonego "/" (nie wymaga NUL-a na końcu).
bool number_in_field(const uint8_t* t, size_t n, size_t field, double* out) {
  size_t start = 0;
  for (size_t f = 0; f < field; ++f) {
    while (start < n && t[start] != '/') ++start;
    if (start >= n) return false;  // zabrakło pola
    ++start;
  }
  size_t end = start;
  while (end < n && t[end] != '/') ++end;
  for (size_t i = start; i < end; ++i) {
    const bool minus = t[i] == '-' && i + 1 < end && is_digit(t[i + 1]);
    if (!is_digit(t[i]) && !minus) continue;
    char buf[260];
    size_t k = 0;
    size_t j = i;
    if (minus) buf[k++] = t[j++];
    while (j < end && is_digit(t[j])) buf[k++] = static_cast<char>(t[j++]);
    if (j + 1 < end && (t[j] == ',' || t[j] == '.') && is_digit(t[j + 1])) {
      buf[k++] = '.';
      ++j;
      while (j < end && is_digit(t[j])) buf[k++] = static_cast<char>(t[j++]);
    }
    buf[k] = '\0';
    *out = std::strtod(buf, nullptr);
    return true;
  }
  return false;
}

// Odpowiednik _TEMPERATURE.fullmatch(text.strip()) dla jednej części bez "/": liczba ze
// znakiem, opcjonalnie spacje, opcjonalnie "°C" (bajty B0 43), po czym koniec. Zwraca wartość.
bool full_match_temperature(const uint8_t* t, size_t n, double* out) {
  while (n > 0 && is_space(t[0])) {
    ++t;
    --n;
  }
  while (n > 0 && is_space(t[n - 1])) --n;
  char buf[260];
  size_t k = 0, i = 0;
  if (i < n && (t[i] == '+' || t[i] == '-')) buf[k++] = static_cast<char>(t[i++]);
  const size_t digits_at = i;
  while (i < n && is_digit(t[i])) buf[k++] = static_cast<char>(t[i++]);
  if (i == digits_at) return false;
  if (i < n && (t[i] == ',' || t[i] == '.')) {
    buf[k++] = '.';
    ++i;
    const size_t frac_at = i;
    while (i < n && is_digit(t[i])) buf[k++] = static_cast<char>(t[i++]);
    if (i == frac_at) return false;
  }
  buf[k] = '\0';
  while (i < n && is_space(t[i])) ++i;
  if (i + 1 < n && t[i] == 0xB0 && t[i + 1] == 'C') i += 2;
  while (i < n && is_space(t[i])) ++i;
  if (i != n) return false;
  *out = std::strtod(buf, nullptr);
  return true;
}

// Jedna linia opisu na obserwację (albo żadną). body to tekst bez zakończenia NUL.
bool line_observation(const uint8_t* body, size_t len, uint16_t caption, uint16_t first, uint16_t second,
                      uint32_t address, Observation* out) {
  if (len == 3 && body[0] == 0xFF) {
    for (const OnOffCaption& c : kOnOff) {
      if (c.caption != caption) continue;
      const uint16_t ref = le16(body + 1);
      if (ref != kTxtOff && ref != kTxtOn) return false;
      *out = make(c.key, c.channel, 0.0, address);
      out->flag = ref == kTxtOn;
      return true;
    }
    return false;
  }
  for (const NumericCaption& c : kNumeric) {
    if (c.caption != caption) continue;
    double v = 0;
    if (!number_in_field(body, len, c.field, &v)) return false;
    *out = make(c.key, c.channel, v, address);
    return true;
  }
  // Zapasowo: kody kanałów AF..VI5 w polach first/second i tekst z jednostką °C.
  uint16_t code = 0;
  if (first >= kChannelBase && first < kChannelBase + 12) code = first;
  else if (second >= kChannelBase && second < kChannelBase + 12) code = second;
  else return false;
  // Tekst po zamianie "`C" -> "°C" (0x60 'C' -> 0xB0 'C'); sprawdzamy kopię.
  uint8_t text[256];
  if (len > sizeof text) return false;
  std::memcpy(text, body, len);
  bool degrees = false;
  for (size_t i = 0; i + 1 < len; ++i) {
    if (text[i] == 0x60 && text[i + 1] == 'C') text[i] = 0xB0;
    if (text[i] == 0xB0 && text[i + 1] == 'C') degrees = true;
  }
  if (!degrees) return false;
  for (size_t i = 0; i < len; ++i)
    if (text[i] == '/') return false;  // kilka części albo część bez liczby: brak obserwacji
  double v = 0;
  if (!full_match_temperature(text, len, &v)) return false;
  const ChannelKey& ck = kChannelKeys[code - kChannelBase];
  *out = make(ck.key, ck.channel, v, address);
  return true;
}

// Obszar rekordów strony za kopertą (pusty, gdy strona za krótka).
void record_region(const uint8_t* payload, size_t len, const uint8_t** region, size_t* rlen) {
  *region = payload;
  *rlen = 0;
  if (len < 6) return;
  const uint16_t cursor = le16(payload + 4) & 0x7FFF;
  const size_t offset = cursor != 0 ? 6 : 11;
  if (len < offset) return;
  *region = payload + offset;
  *rlen = len - offset;
}

// Przeszukanie strumienia obszarów rekordów w poszukiwaniu linii z opisem (_scan_caption_lines).
template <class F>
void scan_lines(const uint8_t* b, size_t n, F&& visit) {
  const long limit = static_cast<long>(n) - 11;
  long i = 0;
  while (i < limit) {
    const size_t p = static_cast<size_t>(i);
    const uint8_t typ = b[p];
    const uint8_t group = b[p + 2];
    if (typ > 3 || group >= 0x40) {
      ++i;
      continue;
    }
    const uint16_t first = le16(b + p + 3);
    const uint16_t second = le16(b + p + 5);
    const uint16_t caption = le16(b + p + 7);
    const size_t size = static_cast<size_t>(b[p + 9]) + 1;
    if (p + 10 + size > n) {
      ++i;
      continue;
    }
    const uint8_t* value = b + p + 10;
    const size_t body_len = size - 1;
    bool is_text = true;
    for (size_t k = 0; k < body_len; ++k)
      if (value[k] < 0x20 || value[k] >= 0x7F) is_text = false;
    const bool is_ref = body_len == 3 && value[0] == 0xFF;
    const bool in_range = ((first > 0x300 && first < 0x900) || first == 1614) && caption > 0x300 && caption < 0x900;
    if (!(size > 1 && size < 40 && value[body_len] == 0 && in_range && (is_text || is_ref))) {
      ++i;
      continue;
    }
    visit(value, body_len, caption, first, second);
    i += static_cast<long>(10 + size);
  }
}

}  // namespace

const char* key_name(Key k) {
  const size_t i = static_cast<size_t>(k);
  return i < kKeyCount ? kKeyNames[i] : "?";
}

bool key_is_flag(Key k) { return static_cast<size_t>(k) >= static_cast<size_t>(Key::BoilerPump) && k != Key::Count; }

double half_to_quantity(uint16_t raw) {
  const uint32_t n = static_cast<uint32_t>(raw) * 10u;
  uint32_t q = n / 64u;
  const uint32_t r = n % 64u;
  if (r > 32u || (r == 32u && (q & 1u))) ++q;  // połówki do parzystej
  return static_cast<double>(q) / 10.0 - 64.0;
}

void Decoder::reset() {
  win_count_ = 0;
  win_total_ = 0;
}

void Decoder::feed(const Frame& f) {
  if (f.kind == kKindType1 && f.address == kAddrWg1000) {
    c0_wg(f);
  } else if (f.kind == kKindType2 && f.address == kAddrC0Reply) {
    c0_reply(f);
  } else if (f.kind == kKindType1 && f.address == kAddrDisplay && f.payload_len >= 4 &&
             std::memcmp(f.payload, kDisplayPrefix, 4) == 0) {
    display(f);
  }
}

// --- C0 do WG1000 -------------------------------------------------------------

void Decoder::c0_wg(const Frame& f) {
  const uint8_t* p = f.payload;
  const size_t n = f.payload_len;
  if (n < 6 || p[0] != 0xC0 || p[1] != 0x00) return;
  const uint32_t src = f.address;
  size_t off = 6;
  while (off + 2 <= n) {
    const uint8_t tag = p[off];
    const size_t size = p[off + 1];
    if (size < 2 || off + size > n) break;
    const uint8_t* d = p + off + 2;
    const size_t dlen = size - 2;
    if (tag == 2 && dlen > 0) {
      const uint8_t sub = d[0];
      if (sub == 0 && dlen >= 9) {
        const uint16_t af = le16(d + 3), af_min = le16(d + 5), af_max = le16(d + 7);
        if (af) emit(make_half(Key::OutdoorTemp, 0, af, src));
        if (af_min) emit(make_half(Key::OutdoorTempMin, 0, af_min, src));
        if (af_max) emit(make_half(Key::OutdoorTempMax, 0, af_max, src));
      } else if (sub >= 1 && sub <= 4 && dlen >= 21) {
        const uint16_t temp = le16(d + 2), humid = le16(d + 4), comfort = le16(d + 17), reduced = le16(d + 19);
        if (temp) emit(make_half(Key::RoomTemp, sub, temp, src));
        if (humid) emit(make_half(Key::RoomHumidity, sub, humid, src));
        if (comfort) emit(make_half(Key::ComfortSetpoint, sub, comfort, src));
        if (reduced) emit(make_half(Key::ReducedSetpoint, sub, reduced, src));
      } else if (sub == 5 && dlen >= 21) {
        const uint16_t sf = le16(d + 2), comfort = le16(d + 17), wf = le16(d + 19);
        if (sf) emit(make_half(Key::DhwTemp, 0, sf, src));
        if (comfort) emit(make_half(Key::ComfortSetpoint, 5, comfort, src));
        if (wf) emit(make_half(Key::BoilerTemp, 0, wf, src));
      }
    } else if (tag == 3 && size == 11 && dlen >= 9 && on_rtc_ != nullptr) {
      Rtc r;
      r.flags = d[0];
      r.hour = d[1];
      r.minute = d[2];
      r.second = d[3];
      r.day = d[4];
      r.month = d[5];
      r.year = le16(d + 6);
      r.weekday = d[8];
      r.source_address = src;
      on_rtc_(ctx_, r);
    }
    off += size;
  }
}

// --- krótkie odpowiedzi na FFC0FF ---------------------------------------------

void Decoder::c0_reply(const Frame& f) {
  const uint8_t* p = f.payload;
  const size_t n = f.payload_len;
  uint16_t temp = 0, humid = 0;
  uint8_t channel = 0;
  if (n >= 8 && p[0] == 0x00 && p[1] == 0x0B) {
    temp = be16(p + 4);
    humid = be16(p + 6);
    channel = 1;
  } else if (n >= 6 && p[0] == 0x02 && p[1] == 0x03) {
    temp = le16(p + 2);
    humid = le16(p + 4);
    channel = 2;
  } else {
    return;
  }
  if (temp) emit(make_half(Key::RoomTemp, channel, temp, f.address));
  if (humid) emit(make_half(Key::RoomHumidity, channel, humid, f.address));
}

// --- strony wyświetlacza ------------------------------------------------------

void Decoder::window_push(const uint8_t* region, size_t len) {
  if (win_count_ == kDisplayWindow) {  // najstarsza strona wypada
    const size_t drop = win_len_[0];
    std::memmove(win_, win_ + drop, win_total_ - drop);
    std::memmove(win_len_, win_len_ + 1, (kDisplayWindow - 1) * sizeof win_len_[0]);
    win_total_ -= drop;
    --win_count_;
  }
  if (len > 0) std::memcpy(win_ + win_total_, region, len);
  win_len_[win_count_++] = static_cast<uint16_t>(len);
  win_total_ += len;
}

void Decoder::display(const Frame& f) {
  const uint8_t* payload = f.payload;
  const size_t plen = f.payload_len;
  const uint32_t src = f.address;
  Batch latest;

  // 1. Rekordy bieżącej strony (decode_display). Cała strona odpada, gdy któryś rekord
  //    ma zły terminator; niedokończone bajty na końcu czekają na następną stronę.
  if (plen >= 6) {
    const uint16_t cursor = le16(payload + 4) & 0x7FFF;
    const size_t offset = cursor != 0 ? 6 : 11;
    if (plen >= offset) {
      const uint8_t* region = payload + offset;
      const size_t rlen = plen - offset;
      bool valid = true;
      for (int pass = 0; pass < 2 && valid; ++pass) {  // 0: sprawdzenie, 1: obserwacje
        size_t off = 0;
        while (off < rlen) {
          if (rlen - off < kRecordHeader + 1) break;
          const uint8_t* r = region + off;
          const size_t size = r[9];
          const size_t start = off + kRecordHeader;
          const size_t end = start + size;
          if (end >= rlen) break;
          if (region[end] != 0) {
            valid = false;
            break;
          }
          if (pass == 1) {
            Observation o;
            if (line_observation(region + start, size, le16(r + 7), le16(r + 3), le16(r + 5), src, &o)) latest.upsert(o);
          }
          off = end + 1;
        }
      }
      if (!valid) latest.n = 0;  // pass 1 nie zdążył niczego dodać
    }
  }

  // 2. Okno: linie z tej strony albo nowo dopełnione przez sklejenie z poprzednimi.
  const uint8_t* region;
  size_t rlen;
  record_region(payload, plen, &region, &rlen);
  KeySet prior, current;
  scan_lines(win_, win_total_, [&](const uint8_t* b, size_t n, uint16_t cap, uint16_t first, uint16_t second) {
    Observation o;
    if (line_observation(b, n, cap, first, second, src, &o)) prior.add(o);
  });
  scan_lines(region, rlen, [&](const uint8_t* b, size_t n, uint16_t cap, uint16_t first, uint16_t second) {
    Observation o;
    if (line_observation(b, n, cap, first, second, src, &o)) current.add(o);
  });
  window_push(region, rlen);
  scan_lines(win_, win_total_, [&](const uint8_t* b, size_t n, uint16_t cap, uint16_t first, uint16_t second) {
    Observation o;
    if (!line_observation(b, n, cap, first, second, src, &o)) return;
    if (current.has(o) || !prior.has(o)) latest.upsert(o);
  });

  for (size_t i = 0; i < latest.n; ++i) emit(latest.items[i]);
}

}  // namespace atmosframe

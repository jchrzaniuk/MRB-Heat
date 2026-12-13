// Testy jednostkowe dekodera telemetrii. Szerokie porównanie z py-atmos-serial robią
// przypadki wyroczni (ctest oracle_telemetry_*); tu są małe, czytelne scenariusze.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "atmosframe/telemetry.h"
#include "minitest.h"

using namespace atmosframe;
using Bytes = std::vector<uint8_t>;

namespace {

struct Got {
  std::vector<Observation> obs;
  std::vector<Rtc> rtc;
};

void on_obs(void* ctx, const Observation& o) { static_cast<Got*>(ctx)->obs.push_back(o); }
void on_rtc(void* ctx, const Rtc& r) { static_cast<Got*>(ctx)->rtc.push_back(r); }

uint16_t half(double v) { return static_cast<uint16_t>(std::lround((v + 64) * 64)); }
void le16(Bytes& b, uint16_t v) { b.push_back(v & 0xFF); b.push_back(v >> 8); }
void be16(Bytes& b, uint16_t v) { b.push_back(v >> 8); b.push_back(v & 0xFF); }
void cat(Bytes& a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); }

Bytes tag(uint8_t t, const Bytes& data) {
  Bytes b{t, static_cast<uint8_t>(data.size() + 2)};
  cat(b, data);
  return b;
}
Bytes outdoor(double af, double mn, double mx) {
  Bytes d{0, 0, 0};
  le16(d, af ? half(af) : 0);
  le16(d, mn ? half(mn) : 0);
  le16(d, mx ? half(mx) : 0);
  return tag(2, d);
}
Bytes room(uint8_t sub, uint16_t t, uint16_t h, uint16_t comfort, uint16_t reduced) {
  Bytes d(21, 0);
  d[0] = sub;
  d[2] = t & 0xFF; d[3] = t >> 8; d[4] = h & 0xFF; d[5] = h >> 8;
  d[17] = comfort & 0xFF; d[18] = comfort >> 8; d[19] = reduced & 0xFF; d[20] = reduced >> 8;
  return tag(2, d);
}
Bytes c0(const std::vector<Bytes>& tags) {
  Bytes p{0xC0, 0, 0, 0, 0, 0};
  for (const Bytes& t : tags) cat(p, t);
  return p;
}

Frame frame(uint8_t kind, uint32_t addr, const Bytes& p) {
  Frame f;
  f.kind = kind;
  f.address = addr;
  f.payload = p.data();
  f.payload_len = p.size();
  return f;
}

Bytes record(uint16_t caption, const std::string& body, uint16_t first = 0x400, uint16_t second = 0, uint8_t term = 0) {
  Bytes r{0, 0, 1};
  le16(r, first);
  le16(r, second);
  le16(r, caption);
  r.push_back(static_cast<uint8_t>(body.size()));
  r.insert(r.end(), body.begin(), body.end());
  r.push_back(term);
  return r;
}
Bytes onoff(uint16_t caption, bool on) {
  std::string b = "\xff";
  b += static_cast<char>((on ? 2008 : 2007) & 0xFF);
  b += static_cast<char>((on ? 2008 : 2007) >> 8);
  return record(caption, b);
}
Bytes page(const Bytes& records, uint16_t cursor = 1) {
  Bytes p{0x08, 0x05, 0x06, 0x10};
  le16(p, cursor);
  if (!(cursor & 0x7FFF)) p.resize(p.size() + 5, 0);
  cat(p, records);
  return p;
}

const Observation* find(const Got& g, Key k, uint8_t ch = 0) {
  for (const Observation& o : g.obs)
    if (o.key == k && o.channel == ch) return &o;
  return nullptr;
}

}  // namespace

TEST(half_scale) {
  CHECK(half_to_quantity(0) == -64.0);
  CHECK(half_to_quantity(half(20.5)) == 20.5);
  CHECK(std::fabs(half_to_quantity(half(-12.3)) - -12.3) < 1e-9);
  CHECK(half_to_quantity(0x4000) == 192.0);
  // 16 * 10 / 64 = 2.5 -> 2 (połówka do parzystej), 48 * 10 / 64 = 7.5 -> 8, jak round() w Pythonie
  CHECK(half_to_quantity(16) == 0.2 - 64.0);
  CHECK(half_to_quantity(48) == 0.8 - 64.0);
  CHECK(std::strcmp(key_name(Key::AuxTemp5), "aux_temp_5") == 0);
  CHECK(std::strcmp(key_name(Key::CircuitPump), "circuit_pump") == 0);
  CHECK(key_is_flag(Key::BoilerPump) && !key_is_flag(Key::ReducedSetpoint));
}

TEST(c0_wg_outdoor_and_rtc) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes rtc{1, 13, 45, 7, 13, 12};
  le16(rtc, 2026);
  rtc.push_back(7);
  Bytes p = c0({outdoor(-12.5, -18.0, 3.5), tag(3, rtc)});
  d.feed(frame(kKindType1, kAddrWg1000, p));
  CHECK_EQ(g.obs.size(), 3);
  CHECK(g.obs[0].key == Key::OutdoorTemp && g.obs[0].value == -12.5 && g.obs[0].channel == 0);
  CHECK(g.obs[1].key == Key::OutdoorTempMin && g.obs[1].value == -18.0);
  CHECK(g.obs[2].key == Key::OutdoorTempMax && g.obs[2].value == 3.5);
  CHECK_EQ(g.obs[0].source_address, kAddrWg1000);
  CHECK_EQ(g.rtc.size(), 1);
  CHECK(g.rtc[0].hour == 13 && g.rtc[0].minute == 45 && g.rtc[0].year == 2026 && g.rtc[0].weekday == 7);
}

TEST(c0_wg_zero_means_missing) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  d.feed(frame(kKindType1, kAddrWg1000, c0({outdoor(0, 0, 0)})));
  d.feed(frame(kKindType1, kAddrWg1000, c0({room(2, 0, half(55.5), 0, half(16))})));
  CHECK_EQ(g.obs.size(), 2);
  CHECK(g.obs[0].key == Key::RoomHumidity && g.obs[0].channel == 2 && g.obs[0].value == 55.5);
  CHECK(g.obs[1].key == Key::ReducedSetpoint && g.obs[1].value == 16.0);
}

TEST(c0_wg_rooms_and_dhw) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  d.feed(frame(kKindType1, kAddrWg1000, c0({room(1, half(-3.5), half(40), half(21), half(17.5))})));
  d.feed(frame(kKindType1, kAddrWg1000, c0({room(5, half(52.5), 0, half(50), half(48.5))})));
  CHECK(find(g, Key::RoomTemp, 1)->value == -3.5);
  CHECK(find(g, Key::ComfortSetpoint, 1)->value == 21.0);
  CHECK(find(g, Key::DhwTemp)->value == 52.5);
  CHECK(find(g, Key::ComfortSetpoint, 5)->value == 50.0);
  CHECK(find(g, Key::BoilerTemp)->value == 48.5);
  CHECK(find(g, Key::ReducedSetpoint, 5) == nullptr);
}

TEST(c0_wg_rejects_malformed) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes good = c0({outdoor(1, 0, 0)});
  d.feed(frame(kKindType2, kAddrWg1000, good));             // zły rodzaj
  d.feed(frame(kKindType1, 0x0308C2, good));                // zły adres
  Bytes bad_prefix = good;
  bad_prefix[1] = 1;
  d.feed(frame(kKindType1, kAddrWg1000, bad_prefix));
  Bytes truncated(good.begin(), good.end() - 3);            // tag ucięty
  d.feed(frame(kKindType1, kAddrWg1000, truncated));
  Bytes short_room = c0({tag(2, Bytes(20, 0))});
  short_room[6 + 2] = 1;                                    // sub 1, ale tylko 20 B
  d.feed(frame(kKindType1, kAddrWg1000, short_room));
  d.feed(frame(kKindType1, kAddrWg1000, Bytes{0xC0, 0, 0, 0, 0}));
  CHECK_EQ(g.obs.size(), 0);
  CHECK_EQ(g.rtc.size(), 0);
}

TEST(c0_reply_both_shapes) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes a{0x00, 0x0B, 0, 0};
  be16(a, half(20.5));
  be16(a, half(45.5));
  d.feed(frame(kKindType2, kAddrC0Reply, a));
  Bytes b{0x02, 0x03};
  le16(b, half(-2.5));
  le16(b, 0);
  d.feed(frame(kKindType2, kAddrC0Reply, b));
  d.feed(frame(kKindType2, kAddrC0Reply, Bytes{0x00}));  // samo potwierdzenie
  d.feed(frame(kKindType1, kAddrC0Reply, b));            // zły rodzaj
  CHECK_EQ(g.obs.size(), 3);
  CHECK(find(g, Key::RoomTemp, 1)->value == 20.5);
  CHECK(find(g, Key::RoomHumidity, 1)->value == 45.5);
  CHECK(find(g, Key::RoomTemp, 2)->value == -2.5);
  CHECK(find(g, Key::RoomHumidity, 2) == nullptr);
  CHECK_EQ(g.obs[0].source_address, kAddrC0Reply);
}

TEST(display_lines_and_flags) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes r = record(1014, "-4,5`C");
  cat(r, record(1091, "63,5`C"));
  cat(r, record(1321, "41,5`C / 45,0`C"));
  cat(r, record(1283, "--- / 21,0`C"));
  cat(r, record(1313, "37 %"));
  cat(r, onoff(1205, true));
  cat(r, onoff(1297, false));
  d.feed(frame(kKindType1, kAddrDisplay, page(r)));
  CHECK(find(g, Key::OutdoorTemp)->value == -4.5);
  CHECK(find(g, Key::BoilerTemp)->value == 63.5);
  CHECK(find(g, Key::FlowSetpoint, 1)->value == 45.0);
  CHECK(find(g, Key::RoomSetpoint, 1)->value == 21.0);  // bieżąca "---" nie jest liczbą, pole 1 tak
  CHECK(find(g, Key::MixerPosition, 1)->value == 37.0);
  CHECK(find(g, Key::BoilerPump)->flag);
  CHECK(!find(g, Key::CircuitPump, 1)->flag);
  CHECK_EQ(g.obs[0].source_address, kAddrDisplay);
}

TEST(display_missing_current_value) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  d.feed(frame(kKindType1, kAddrDisplay, page(record(1014, "---"))));
  CHECK_EQ(g.obs.size(), 0);
}

TEST(display_bad_terminator_drops_page_but_scan_finds_lines) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes r = record(1014, "11,0`C");
  cat(r, record(1016, "22,0`C", 0x400, 0, 7));
  cat(r, record(1091, "33,0`C"));
  d.feed(frame(kKindType1, kAddrDisplay, page(r)));
  // Rekordy strukturalne odpadają, ale skaner okna widzi linie z poprawnym terminatorem.
  CHECK(find(g, Key::OutdoorTemp) != nullptr);
  CHECK(find(g, Key::BoilerTemp) != nullptr);
  CHECK(find(g, Key::FlueTemp) == nullptr);
}

TEST(display_line_split_between_pages) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes r = record(1091, "71,5`C");
  cat(r, record(1080, "58,0`C"));
  cat(r, record(1014, "-7,5`C"));
  const size_t cut = record(1091, "71,5`C").size() + 12;  // w środku drugiego rekordu
  d.feed(frame(kKindType1, kAddrDisplay, page(Bytes(r.begin(), r.begin() + cut))));
  CHECK(find(g, Key::BoilerTemp) != nullptr);
  CHECK(find(g, Key::DhwTemp) == nullptr);
  g.obs.clear();
  d.feed(frame(kKindType1, kAddrDisplay, page(Bytes(r.begin() + cut, r.end()))));
  CHECK(find(g, Key::DhwTemp)->value == 58.0);       // dopełnione sklejeniem
  CHECK(find(g, Key::OutdoorTemp)->value == -7.5);   // z bieżącej strony
  CHECK(find(g, Key::BoilerTemp) == nullptr);        // z cache, nie publikowane ponownie
}

TEST(display_window_expires_after_12_pages) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  d.feed(frame(kKindType1, kAddrDisplay, page(record(1014, "1,0`C"))));
  for (int i = 0; i < 12; ++i) d.feed(frame(kKindType1, kAddrDisplay, page(record(1091, "50,0`C"))));
  g.obs.clear();
  // Stara wartość wypadła z okna, więc nowa wartość tego klucza jest świeża także przy
  // dopisaniu przez inną stronę; tu: ta sama strona z nową wartością.
  d.feed(frame(kKindType1, kAddrDisplay, page(record(1014, "2,0`C"))));
  CHECK(find(g, Key::OutdoorTemp)->value == 2.0);
  CHECK_EQ(g.obs.size(), 1);
}

TEST(display_channel_code_fallback) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes r = record(900, "21,5`C", 0x0627);          // AF
  cat(r, record(901, "-3,2`C", 0x062A));            // VF1
  cat(r, record(902, "9,0", 0x062B));               // bez °C: pominięte
  cat(r, record(903, "10,0`C/11,0`C", 0x062C));     // dwie wartości: pominięte
  cat(r, record(904, "14,5 `C", 0x0632));           // VI5
  d.feed(frame(kKindType1, kAddrDisplay, page(r)));
  CHECK_EQ(g.obs.size(), 3);
  CHECK(find(g, Key::OutdoorTemp)->value == 21.5);
  CHECK(find(g, Key::FlowTemp, 1)->value == -3.2);
  CHECK(find(g, Key::AuxTemp5)->value == 14.5);
}

TEST(display_ignores_foreign_frames) {
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  Bytes p = page(record(1014, "5,0`C"));
  Bytes other_prefix = p;
  other_prefix[3] = 0x11;
  d.feed(frame(kKindType1, kAddrDisplay, other_prefix));
  d.feed(frame(kKindType2, kAddrDisplay, p));
  d.feed(frame(kKindType1, 0x000011, p));
  d.feed(frame(kKindType4, kAddrDisplay, Bytes()));
  Frame empty;
  empty.kind = kKindTypeF;
  d.feed(empty);
  CHECK_EQ(g.obs.size(), 0);
}

TEST(decoder_without_callbacks_is_safe) {
  Decoder d(nullptr, nullptr, nullptr);
  Bytes rtc{1, 13, 45, 7, 13, 12, 0xEA, 0x07, 7};
  d.feed(frame(kKindType1, kAddrWg1000, c0({outdoor(1, 2, 3), tag(3, rtc)})));
  d.feed(frame(kKindType1, kAddrDisplay, page(record(1014, "5,0`C"))));
  d.reset();
}

TEST(random_payloads_do_not_overrun) {
  // Pseudolosowe payloady o długości 0..256 dla wszystkich ścieżek; sens ma tylko brak
  // błędów pamięci pod ASan/UBSan (zgodność z Pythonem sprawdza wyrocznia).
  Got g;
  Decoder d(on_obs, on_rtc, &g);
  uint32_t x = 12345;
  auto rnd = [&x]() { x = x * 1664525u + 1013904223u; return x >> 16; };
  const uint32_t addrs[] = {kAddrWg1000, kAddrC0Reply, kAddrDisplay};
  for (int i = 0; i < 20000; ++i) {
    const uint32_t a = addrs[rnd() % 3];
    Bytes p(rnd() % 257);
    for (uint8_t& b : p) b = static_cast<uint8_t>(rnd());
    if (a == kAddrWg1000 && p.size() > 2) { p[0] = 0xC0; p[1] = 0; }
    if (a == kAddrDisplay && p.size() > 4) { p[0] = 8; p[1] = 5; p[2] = 6; p[3] = 0x10; }
    if (a == kAddrDisplay && p.size() > 20 && (rnd() & 1)) {
      // wstaw prawdziwy rekord w losowym miejscu
      Bytes r = record(static_cast<uint16_t>(1000 + rnd() % 400), "12,5`C");
      for (size_t k = 0; k < r.size() && 11 + k < p.size(); ++k) p[11 + k] = r[k];
    }
    d.feed(frame(a == kAddrC0Reply ? kKindType2 : kKindType1, a, p));
    if (g.obs.size() > 1000) g.obs.clear();
  }
  CHECK(true);
}

int main() { return minitest::run_all(); }

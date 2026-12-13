// Testy atmos_core: ramki z bajtów, dekodowanie, przeterminowanie, diagnostyka, reguła publikacji.
// Zero ESPHome. Warstwa UART/encji (atmos_listener.cpp) jest cienka i sprawdzana kompilacją
// oraz `esphome config`; bajty z UART-a odtwarza tu feed() w kawałkach (atrapa UART-a).
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "atmos_core.h"
#include "minitest.h"

using namespace atmos_listener;
using atmosframe::Key;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes read_all(const std::string& path) {
  Bytes out;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) return out;
  uint8_t buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
  std::fclose(f);
  return out;
}

Bytes make_frame(uint8_t kind, uint32_t addr, const Bytes& payload) {
  uint8_t buf[300];
  const size_t n = atmosframe::build_frame(buf, sizeof buf, 1, kind, addr, payload.data(), payload.size());
  return Bytes(buf, buf + n);
}

uint16_t half(double v) { return static_cast<uint16_t>((v + 64) * 64 + 0.5); }

// C0 do WG1000: temperatura zewnętrzna -5,5 (min -9,5, max 1,0) i pomieszczenie 1: 21,5 st., 48,5 %, komfort 22, obniżenie 18.
Bytes c0_payload() {
  Bytes p{0xC0, 0, 0, 0, 0, 0};
  Bytes out{2, 0x0B, 0, 0, 0};
  auto le = [](Bytes& b, uint16_t v) { b.push_back(v & 0xFF); b.push_back(v >> 8); };
  le(out, half(-5.5));
  le(out, half(-9.5));
  le(out, half(1.0));
  p.insert(p.end(), out.begin(), out.end());
  Bytes room(21, 0);
  room[0] = 1;
  const uint16_t t = half(21.5), h = half(48.5), c = half(22), r = half(18);
  room[2] = t & 0xFF; room[3] = t >> 8; room[4] = h & 0xFF; room[5] = h >> 8;
  room[17] = c & 0xFF; room[18] = c >> 8; room[19] = r & 0xFF; room[20] = r >> 8;
  p.push_back(2);
  p.push_back(static_cast<uint8_t>(room.size() + 2));
  p.insert(p.end(), room.begin(), room.end());
  return p;
}

}  // namespace

TEST(c0_frame_in_chunks) {
  Core c;
  const Bytes f = make_frame(atmosframe::kKindType1, atmosframe::kAddrWg1000, c0_payload());
  CHECK(f.size() > 20);
  for (size_t i = 0; i < f.size(); i += 3) c.feed(f.data() + i, f.size() - i < 3 ? f.size() - i : 3, 100);
  double v = 0;
  CHECK(c.get_value(Key::OutdoorTemp, 0, 200, &v) && v == -5.5);
  CHECK(c.get_value(Key::OutdoorTempMin, 0, 200, &v) && v == -9.5);
  CHECK(c.get_value(Key::RoomTemp, 1, 200, &v) && v == 21.5);
  CHECK(c.get_value(Key::RoomHumidity, 1, 200, &v) && v == 48.5);
  CHECK(c.get_value(Key::ComfortSetpoint, 1, 200, &v) && v == 22.0);
  CHECK(c.get_value(Key::ReducedSetpoint, 1, 200, &v) && v == 18.0);
  CHECK(!c.get_value(Key::RoomTemp, 2, 200, &v));
  CHECK(!c.get_value(Key::BoilerTemp, 0, 200, &v));
  CHECK(!c.get_value(Key::RoomTemp, 7, 200, &v));  // kanał poza zakresem
  CHECK_EQ(c.diag(Diag::FramesOk), 1);
  atmosframe::Rtc r;
  CHECK(!c.get_rtc(&r));
}

TEST(stale_and_fresh) {
  Core c;
  c.set_stale_timeout_ms(1000);
  CHECK(!c.data_fresh(0));
  uint32_t age = 0;
  CHECK(!c.frame_age_ms(0, &age));
  const Bytes f = make_frame(atmosframe::kKindType1, atmosframe::kAddrWg1000, c0_payload());
  c.feed(f.data(), f.size(), 5000);
  double v = 0;
  CHECK(c.data_fresh(5500));
  CHECK(c.get_value(Key::OutdoorTemp, 0, 5500, &v));
  CHECK(c.frame_age_ms(5700, &age) && age == 700);
  CHECK(!c.data_fresh(6001));
  CHECK(!c.get_value(Key::OutdoorTemp, 0, 6001, &v));  // przeterminowana = niedostępna
  c.set_stale_timeout_ms(0);
  CHECK(c.data_fresh(999999) && c.get_value(Key::OutdoorTemp, 0, 999999, &v));
}

TEST(diagnostics_count_errors) {
  Core c;
  Bytes f = make_frame(atmosframe::kKindType1, atmosframe::kAddrWg1000, c0_payload());
  Bytes bad = f;
  bad.back() ^= 0xFF;  // CRC payloadu
  Bytes junk{1, 2, 3, 4, 5, 6, 7, 8, 9};
  c.feed(junk.data(), junk.size(), 1);
  c.feed(bad.data(), bad.size(), 2);
  c.feed(f.data(), f.size(), 3);
  CHECK_EQ(c.diag(Diag::FramesOk), 1);
  CHECK_EQ(c.diag(Diag::ErrPayloadCrc), 1);
  CHECK(c.diag(Diag::ErrJunk) >= 1);
  CHECK_EQ(c.diag(Diag::ErrHeaderCrc), c.stats().err_header_crc);
  CHECK_EQ(c.diag(Diag::ErrKind), c.stats().err_kind);
}

TEST(core_fits_in_ram_budget) {
  // Core nie ma API do nadawania (brak UART-a i callbacku zapisu); tu tylko budżet pamięci.
  CHECK(sizeof(Core) < 16 * 1024);
}

// Strumień z lib/atmosframe/tests/fixtures/telemetry.bin w kawałkach: ostatnia wartość każdej pary
// (klucz, kanał) w Core ma się zgadzać z niezależnym Parser + Decoder.
namespace {
struct Ref {
  std::map<std::pair<int, int>, std::pair<double, bool>> last;
  atmosframe::Decoder dec;
  atmosframe::Parser parser;
  static void on_obs(void* ctx, const atmosframe::Observation& o) {
    static_cast<Ref*>(ctx)->last[{static_cast<int>(o.key), o.channel}] = {o.value, o.flag};
  }
  static void on_rtc(void*, const atmosframe::Rtc&) {}
  static void on_event(void* ctx, const atmosframe::Event& ev) {
    if (ev.status == atmosframe::Status::Ok) static_cast<Ref*>(ctx)->dec.feed(ev.frame);
  }
  Ref() : dec(&Ref::on_obs, &Ref::on_rtc, this), parser(&Ref::on_event, this) {}
};
}  // namespace

TEST(telemetry_fixture_matches_reference) {
  const Bytes data = read_all(std::string(ATMOSFRAME_FIXTURES_DIR) + "/telemetry.bin");
  CHECK(data.size() > 1000);
  Core c;
  Ref ref;
  const size_t chunk = 61;
  for (size_t i = 0; i < data.size(); i += chunk) {
    const size_t n = data.size() - i < chunk ? data.size() - i : chunk;
    c.feed(data.data() + i, n, 1000);
    ref.parser.feed(data.data() + i, n, 1000);
  }
  CHECK(ref.last.size() > 10);
  size_t checked = 0;
  for (const auto& kv : ref.last) {
    const Key key = static_cast<Key>(kv.first.first);
    const uint8_t ch = static_cast<uint8_t>(kv.first.second);
    if (ch >= kChannels) continue;
    if (atmosframe::key_is_flag(key)) {
      bool b = false;
      CHECK(c.get_flag(key, ch, 1000, &b));
      CHECK(b == kv.second.second);
    } else {
      double v = 0;
      CHECK(c.get_value(key, ch, 1000, &v));
      CHECK(v == kv.second.first);
    }
    ++checked;
  }
  CHECK(checked > 10);
  CHECK_EQ(c.diag(Diag::FramesOk), ref.parser.stats().frames_ok);
  atmosframe::Rtc r;
  CHECK(c.get_rtc(&r));
}

TEST(synthetic_fixture_survives) {
  // Strumień z uszkodzeniami (synthetic.bin): liczniki Core = liczniki parsera, bez crasha.
  const Bytes data = read_all(std::string(ATMOSFRAME_FIXTURES_DIR) + "/synthetic.bin");
  CHECK(data.size() > 1000);
  Core c;
  atmosframe::Parser p([](void*, const atmosframe::Event&) {}, nullptr);
  for (size_t i = 0; i < data.size(); i += 7) {
    const size_t n = data.size() - i < 7 ? data.size() - i : 7;
    c.feed(data.data() + i, n, 1);
    p.feed(data.data() + i, n, 1);
  }
  CHECK_EQ(c.diag(Diag::FramesOk), p.stats().frames_ok);
  CHECK_EQ(c.diag(Diag::ErrPayloadCrc), p.stats().err_payload_crc);
  CHECK_EQ(c.diag(Diag::ErrHeaderCrc), p.stats().err_header_crc);
  CHECK(c.diag(Diag::FramesOk) > 0);
}

TEST(publish_gate) {
  PublishGate g;
  g.configure(5000, 60000);
  CHECK(g.due(false, 100));    // pierwsza publikacja zawsze
  CHECK(!g.due(true, 2000));   // zmiana za wcześnie
  CHECK(g.due(true, 5100));    // zmiana po min
  CHECK(!g.due(false, 30000)); // bez zmiany przed max
  CHECK(g.due(false, 65100));  // odświeżenie po max
  PublishGate z;
  z.configure(0, 0);
  CHECK(z.due(false, 1));
  CHECK(!z.due(false, 1000000));  // max 0 = nigdy
  CHECK(z.due(true, 1000001));
}

int main() { return minitest::run_all(); }

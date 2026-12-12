// Testy plum_core na hoście: wejście = fixtures lib/plumframe (down3.bin, down.bin),
// oczekiwane wartości = lib/plumframe/tests/expected/*.expected.json (z PyPlumIO 0.7.11).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "json.h"
#include "minitest.h"
#include "plum_core.h"

using namespace plum_listener;
using plumframe::Status;

namespace {

const std::string kTests = PLUMFRAME_TESTS_DIR;

std::vector<uint8_t> read_bin(const std::string& rel) {
  std::ifstream f(kTests + "/" + rel, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

pfjson::Value read_json(const std::string& rel) {
  std::ifstream f(kTests + "/" + rel, std::ios::binary);
  std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  pfjson::Value v;
  pfjson::Parser p(s.data(), s.size());
  if (!p.parse(&v)) std::printf("  JSON %s: %s\n", rel.c_str(), p.error().c_str());
  return v;
}

void feed_chunked(Core* c, const std::vector<uint8_t>& d, size_t chunk, uint32_t t_ms) {
  if (chunk == 0) chunk = d.size();
  for (size_t i = 0; i < d.size(); i += chunk) c->feed(d.data() + i, d.size() - i < chunk ? d.size() - i : chunk, t_ms);
}

bool close(double a, double b) { return std::fabs(a - b) <= 1e-6 * std::fmax(1.0, std::fmax(std::fabs(a), std::fabs(b))); }

const pfjson::Value* decoded_of_type(const pfjson::Value& exp, int type, size_t nth = 0) {
  size_t k = 0;
  for (const auto& d : exp.get("decoded")->arr)
    if (static_cast<int>(d.get("type")->num) == type && k++ == nth) return &d;
  return nullptr;
}

double jnum(const pfjson::Value* v) { return v->type == pfjson::Value::Bool ? (v->b ? 1.0 : 0.0) : v->num; }

// Porównuje cały model Core z wynikiem wyroczni dla jednego strumienia.
void check_model(const char* name, Core& c, const pfjson::Value& exp, uint32_t now) {
  const pfjson::Value* st = exp.get("stats");
  const plumframe::Stats& s = c.stats();
  CHECK_EQ(s.frames_ok, static_cast<uint32_t>(st->get("frames_ok")->num));
  CHECK_EQ(s.err_crc, static_cast<uint32_t>(st->get("crc")->num));
  CHECK_EQ(s.err_end, static_cast<uint32_t>(st->get("end")->num));
  CHECK_EQ(s.err_len, static_cast<uint32_t>(st->get("len")->num));
  CHECK_EQ(s.err_junk, static_cast<uint32_t>(st->get("junk")->num));
  CHECK_EQ(s.bytes_junk, static_cast<uint64_t>(st->get("junk_bytes")->num));
  double v = 0;
  CHECK(c.get_metric(Metric::FramesOk, now, &v) && v == st->get("frames_ok")->num);
  CHECK(c.get_metric(Metric::ErrCrc, now, &v) && v == st->get("crc")->num);
  CHECK(c.get_metric(Metric::ErrEnd, now, &v) && v == st->get("end")->num);
  CHECK(c.get_metric(Metric::ErrJunk, now, &v) && v == st->get("junk")->num);

  // SensorData: każde pole z oczekiwanych jest zgodne, każde nieobecne jest niedostępne.
  const pfjson::Value* sd = decoded_of_type(exp, 53);
  CHECK(sd != nullptr);
  if (sd == nullptr) return;
  const pfjson::Value* sens = sd->get("sensors");
  for (size_t i = 0; i < plumframe::kTemperatureCount; ++i) {
    const pfjson::Value* e = sens->get(plumframe::kTemperatureNames[i]);
    const bool got = c.get_metric(metric_temperature(i), now, &v);
    CHECK_EQ(got, e != nullptr);
    if (got && e != nullptr && !close(v, e->num)) {
      ++minitest::failures();
      std::printf("  %s: %s = %g, oczekiwano %g\n", name, plumframe::kTemperatureNames[i], v, e->num);
    }
  }
  struct M { Metric m; const char* key; };
  static const M kMetrics[] = {
      {Metric::FanPower, "fan_power"},           {Metric::FuelLevel, "fuel_level"},
      {Metric::BoilerLoad, "boiler_load"},       {Metric::BoilerPower, "boiler_power"},
      {Metric::FuelConsumption, "fuel_consumption"}, {Metric::HeatingTarget, "heating_target"},
      {Metric::HeatingStatus, "heating_status"}, {Metric::WaterHeaterTarget, "water_heater_target"},
      {Metric::WaterHeaterStatus, "water_heater_status"}, {Metric::PendingAlerts, "pending_alerts"},
      {Metric::LambdaLevel, "lambda_level"},     {Metric::LambdaTarget, "lambda_target"},
      {Metric::LambdaState, "lambda_state"}};
  for (const M& m : kMetrics) {
    const pfjson::Value* e = sens->get(m.key);
    const bool got = c.get_metric(m.m, now, &v);
    CHECK_EQ(got, e != nullptr);
    if (got && e != nullptr && !close(v, e->num)) {
      ++minitest::failures();
      std::printf("  %s: %s = %g, oczekiwano %g\n", name, m.key, v, e->num);
    }
  }
  uint8_t state = 255;
  CHECK(c.get_state(now, &state));
  CHECK_EQ(state, static_cast<uint8_t>(sens->get("state")->num));
  CHECK(std::strcmp(device_state_name(state), "off") == 0);  // oba przechwycenia mają stan 0 (OFF)
  for (size_t i = 0; i < plumframe::kOutputCount; ++i) {
    bool b = false;
    CHECK(c.get_output(i, now, &b));
    CHECK_EQ(b, sens->get(plumframe::kOutputNames[i])->b);
  }
  bool b = false;
  CHECK(c.get_pump_flag(0, now, &b) && b == sens->get("heating_pump_flag")->b);
  CHECK(c.get_pump_flag(1, now, &b) && b == sens->get("water_heater_pump_flag")->b);
  CHECK(c.get_pump_flag(2, now, &b) && b == sens->get("circulation_pump_flag")->b);
  CHECK(c.get_pump_flag(3, now, &b) && b == sens->get("solar_pump_flag")->b);
  char buf[32];
  const pfjson::Value* mods = sens->get("modules");
  for (size_t i = 0; i < plumframe::kModuleCount; ++i) {
    const pfjson::Value* e = mods->get(plumframe::kModuleNames[i]);
    const bool got = c.get_module_version(i, now, buf, sizeof buf);
    CHECK_EQ(got, e != nullptr && e->type == pfjson::Value::Str);
    if (got && e != nullptr) CHECK(e->str == buf);
  }

  // ProgramVersion
  const pfjson::Value* pv = decoded_of_type(exp, 192);
  CHECK(pv != nullptr && c.get_program_version(buf, sizeof buf));
  if (pv != nullptr) CHECK(pv->get("version")->get("software")->str == buf);

  // Schemat i RegulatorData (ostatni schemat i ostatnie wartości ze strumienia)
  const pfjson::Value* sch = decoded_of_type(exp, 213);
  CHECK(sch != nullptr);
  if (sch == nullptr) return;
  const auto& entries = sch->get("regdata_schema")->arr;
  CHECK_EQ(c.schema_entries(), entries.size());
  CHECK(std::strcmp(c.schema_status_text(), "live") == 0);
  CHECK(c.schema_dirty());
  const pfjson::Value* rd = decoded_of_type(exp, 8, 1);  // druga ramka 8 = ze schematem
  CHECK(rd != nullptr && rd->get("regdata") != nullptr);
  if (rd == nullptr) return;
  size_t checked = 0;
  for (const auto& e : entries) {
    const uint16_t pid = static_cast<uint16_t>(e.arr[0].num);
    const pfjson::Value* ev = rd->get("regdata")->get(std::to_string(pid));
    const bool got = c.get_regdata(pid, now, &v);
    const bool want = ev != nullptr && (ev->type == pfjson::Value::Num || ev->type == pfjson::Value::Bool);
    CHECK_EQ(got, want);
    if (got && want) {
      ++checked;
      if (!close(v, jnum(ev))) {
        ++minitest::failures();
        std::printf("  %s: regdata %u = %g, oczekiwano %g\n", name, pid, v, jnum(ev));
      }
    }
  }
  CHECK(checked > 20);
  CHECK(!c.get_regdata(65000, now, &v));
}

}  // namespace

TEST(down3_czysty_strumien_zgodny_z_wyrocznia) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  const auto exp = read_json("expected/down3.expected.json");
  CHECK(!data.empty());
  for (size_t chunk : {0u, 1u, 7u, 333u}) {
    Core c;
    feed_chunked(&c, data, chunk, 1000);
    check_model("down3", c, exp, 1500);
  }
}

TEST(down_strumien_z_bledami_zgodny_z_wyrocznia) {
  const auto data = read_bin("fixtures/emulator/down.bin");
  const auto exp = read_json("expected/down.expected.json");
  CHECK(!data.empty());
  for (size_t chunk : {0u, 1u, 7u, 333u}) {
    Core c;
    feed_chunked(&c, data, chunk, 1000);
    check_model("down", c, exp, 1500);
  }
}

TEST(brak_danych_to_niedostepne_a_nie_zero) {
  Core c;
  double v = -1;
  for (size_t i = 0; i < plumframe::kTemperatureCount; ++i) CHECK(!c.get_metric(metric_temperature(i), 0, &v));
  CHECK(!c.get_metric(Metric::FanPower, 0, &v));
  CHECK(!c.get_metric(Metric::FrameAgeS, 0, &v));
  CHECK(!c.get_metric(Metric::DumpUsedPct, 0, &v));  // brak bufora
  CHECK(c.get_metric(Metric::FramesOk, 0, &v) && v == 0);  // liczniki zawsze są
  CHECK(!c.get_regdata(1024, 0, &v));
  uint8_t st;
  CHECK(!c.get_state(0, &st));
  char buf[16];
  CHECK(!c.get_program_version(buf, sizeof buf));
  CHECK(std::strcmp(c.schema_status_text(), "missing") == 0);
  uint32_t age;
  CHECK(!c.frame_age_ms(0, &age));
}

TEST(dane_starzeja_sie_do_niedostepnych) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  Core c;
  c.set_stale_timeout_ms(1000);
  feed_chunked(&c, data, 0, 10000);
  double v;
  CHECK(c.get_metric(metric_temperature(0), 10500, &v));
  CHECK(!c.get_metric(metric_temperature(0), 12000, &v));
  CHECK(!c.get_regdata(1024, 12000, &v));
  uint8_t st;
  CHECK(!c.get_state(12000, &st));
  CHECK(c.get_metric(Metric::FrameAgeS, 12000, &v) && close(v, 2.0));
  CHECK(c.get_metric(Metric::FramesOk, 12000, &v));  // diagnostyka nie starzeje się
  uint32_t age;
  CHECK(c.frame_age_ms(12000, &age) && age == 2000);
}

TEST(schemat_zapis_i_odtworzenie_po_restarcie) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  const auto exp = read_json("expected/down3.expected.json");
  Core a;
  feed_chunked(&a, data, 0, 1000);
  CHECK(a.schema_dirty());
  size_t len = 0;
  const uint8_t* raw = a.schema_raw(&len);
  CHECK(len > 3);
  // surowy payload = to, czego użyła wyrocznia
  const pfjson::Value* r8 = decoded_of_type(exp, 8, 1);
  std::string hex;
  for (size_t i = 0; i < len; ++i) {
    char h[3];
    std::snprintf(h, sizeof h, "%02x", raw[i]);
    hex += h;
  }
  CHECK(r8->get("schema")->str == hex);
  std::vector<uint8_t> saved(raw, raw + len);
  a.schema_saved();
  CHECK(!a.schema_dirty());

  // „restart”: nowy Core, schemat z pamięci, potem tylko ramki RegulatorData bez ramki 213
  struct Grab {
    std::vector<std::vector<uint8_t>> r8;
  } grab;
  plumframe::Parser p(
      [](void* ctx, const plumframe::Event& ev) {
        if (ev.status == Status::Ok && ev.frame.frame_type == plumframe::kFrameTypeRegulatorData)
          static_cast<Grab*>(ctx)->r8.emplace_back(ev.raw, ev.raw + ev.raw_len);
      },
      &grab);
  p.feed(data.data(), data.size(), 0);
  CHECK(!grab.r8.empty());

  Core b;
  CHECK(b.load_schema(saved.data(), saved.size()));
  CHECK(std::strcmp(b.schema_status_text(), "restored") == 0);
  CHECK(!b.schema_dirty());
  CHECK_EQ(b.schema_entries(), a.schema_entries());
  b.feed(grab.r8.back().data(), grab.r8.back().size(), 5000);
  CHECK(std::strcmp(b.schema_status_text(), "restored") == 0);
  double va, vb;
  size_t same = 0;
  for (const auto& e : decoded_of_type(exp, 213)->get("regdata_schema")->arr) {
    const uint16_t pid = static_cast<uint16_t>(e.arr[0].num);
    const bool ga = a.get_regdata(pid, 1500, &va), gb = b.get_regdata(pid, 5500, &vb);
    CHECK_EQ(ga, gb);
    if (ga && gb && va == vb) ++same;
  }
  CHECK(same > 20);

  // zły/pusty zapis nie psuje stanu
  Core d;
  const uint8_t bad[] = {0xFF, 0xFF, 0x01};
  CHECK(!d.load_schema(bad, sizeof bad));
  const uint8_t empty[] = {0x00, 0x00};
  CHECK(!d.load_schema(empty, sizeof empty));
  CHECK(!d.load_schema(nullptr, 0));
  CHECK(std::strcmp(d.schema_status_text(), "missing") == 0);
}

TEST(schemat_z_magistrali_nie_jest_zapisywany_ponownie_gdy_taki_sam) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  Core a;
  feed_chunked(&a, data, 0, 1000);
  size_t len = 0;
  const uint8_t* raw = a.schema_raw(&len);
  std::vector<uint8_t> saved(raw, raw + len);
  Core b;
  CHECK(b.load_schema(saved.data(), saved.size()));
  feed_chunked(&b, data, 0, 1000);  // zawiera ramkę 213 identyczną z zapisaną
  CHECK(!b.schema_dirty());
  CHECK(std::strcmp(b.schema_status_text(), "live") == 0);
  // inny schemat (jeden wpis typu UnsignedChar) = zmiana, trzeba zapisać
  const uint8_t one[] = {0x01, 0x00, 0x04, 0x00, 0x04};  // 1 wpis: UnsignedChar, param 1024
  uint8_t frame[64];
  const size_t fl = plumframe::build_frame(frame, sizeof frame, 0x56, 0x45, 0x30, 5,
                                           plumframe::kFrameTypeRegulatorDataSchemaResponse, one, sizeof one);
  CHECK(fl > 0);
  b.feed(frame, fl, 2000);
  CHECK(b.schema_dirty());
  CHECK_EQ(b.schema_entries(), 1u);
  // po zmianie schematu stare wartości są unieważnione
  double v;
  CHECK(!b.get_regdata(1024, 2000, &v));
}

TEST(regdata_bez_schematu_jest_liczone_a_nie_zgadywane) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  Core c;
  struct Grab {
    std::vector<uint8_t> first8;
  } g;
  plumframe::Parser p(
      [](void* ctx, const plumframe::Event& ev) {
        auto* gr = static_cast<Grab*>(ctx);
        if (ev.status == Status::Ok && ev.frame.frame_type == plumframe::kFrameTypeRegulatorData && gr->first8.empty())
          gr->first8.assign(ev.raw, ev.raw + ev.raw_len);
      },
      &g);
  p.feed(data.data(), data.size(), 0);
  c.feed(g.first8.data(), g.first8.size(), 100);
  CHECK_EQ(c.regdata_no_schema(), 1u);
  double v;
  CHECK(!c.get_regdata(1024, 100, &v));
  CHECK(c.get_metric(Metric::RegdataBad, 100, &v) && v == 1);
}

namespace {
std::string read_all(Core& c, DumpCursor* cur, size_t piece) {
  std::string out;
  std::vector<char> buf(piece);
  for (int guard = 0; guard < 10000000; ++guard) {
    const size_t n = c.dump_read(cur, buf.data(), buf.size());
    out.append(buf.data(), n);
    if (cur->done() && n == 0) break;
    if (n == 0 && !cur->done()) break;
  }
  return out;
}

struct Lines {
  size_t ok = 0, records = 0, comments = 0, truncated = 0, bad = 0;
  std::vector<std::string> v;
};
Lines parse_dump(const std::string& txt) {
  Lines L;
  std::vector<uint8_t> buf(plumframe::kMaxFrameSize);
  size_t i = 0;
  while (i < txt.size()) {
    size_t e = txt.find('\n', i);
    if (e == std::string::npos) {
      ++L.bad;  // brak końcowego \n
      break;
    }
    plumframe::DumpRecord rec;
    switch (plumframe::dump_parse_line(txt.data() + i, e - i, &rec, buf.data(), buf.size())) {
      case plumframe::DumpParse::Record:
        ++L.records;
        if (rec.status == Status::Ok) ++L.ok;
        L.v.push_back(txt.substr(i, e - i));
        break;
      case plumframe::DumpParse::Skip: ++L.comments; break;
      case plumframe::DumpParse::Truncated: ++L.truncated; break;
      default: ++L.bad;
    }
    i = e + 1;
  }
  return L;
}
}  // namespace

TEST(zrzut_pelny_ma_wszystkie_zdarzenia_i_parsuje_sie_czytnikiem) {
  const auto data = read_bin("fixtures/emulator/down.bin");
  const auto exp = read_json("expected/down.expected.json");
  std::vector<uint8_t> ring(1 << 20);
  Core c;
  c.set_dump_buffer(ring.data(), ring.size());
  feed_chunked(&c, data, 333, 1234);
  DumpCursor cur;
  c.dump_begin(&cur, 0);
  const std::string txt = read_all(c, &cur, 4096);
  const Lines L = parse_dump(txt);
  CHECK_EQ(L.bad, 0u);
  CHECK_EQ(L.truncated, 0u);
  CHECK_EQ(L.comments, 0u);
  CHECK_EQ(L.ok, static_cast<size_t>(exp.get("stats")->get("frames_ok")->num));
  // zdarzenia: wszystkie ramki + błędy (junk w kawałkach jest dłuższy niż liczba serii)
  const double errs = exp.get("stats")->get("crc")->num + exp.get("stats")->get("end")->num;
  CHECK(L.records >= L.ok + static_cast<size_t>(errs));
  CHECK(txt.rfind("1234 ", 0) == 0);
  // te same bajty niezależnie od wielkości porcji odczytu
  for (size_t piece : {1u, 7u, 100u, 5000u}) {
    DumpCursor c2;
    c.dump_begin(&c2, 0);
    CHECK(read_all(c, &c2, piece) == txt);
  }
  double v;
  CHECK(c.get_metric(Metric::DumpUsedPct, 0, &v) && v > 0 && v < 100);
}

TEST(zrzut_kolowy_trzyma_najnowsze_i_zostaje_poprawny) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  std::vector<uint8_t> ring(4096);
  Core c;
  c.set_dump_buffer(ring.data(), ring.size());
  Core ref;
  std::vector<uint8_t> big(1 << 20);
  ref.set_dump_buffer(big.data(), big.size());
  feed_chunked(&c, data, 97, 50);
  feed_chunked(&ref, data, 97, 50);
  CHECK(c.dump_overwritten() > 0);
  CHECK(c.dump_used() <= ring.size());
  DumpCursor cur, cr;
  c.dump_begin(&cur, 0);
  ref.dump_begin(&cr, 0);
  const std::string txt = read_all(c, &cur, 512);
  const std::string full = read_all(ref, &cr, 4096);
  const Lines L = parse_dump(txt);
  CHECK_EQ(L.bad, 0u);
  CHECK_EQ(L.comments, 1u);  // komentarz o wyparciu
  CHECK(txt.rfind("# ", 0) == 0);
  CHECK(L.records > 0 && L.records < parse_dump(full).records);
  // to jest sufiks pełnego zrzutu (po komentarzu)
  const std::string body = txt.substr(txt.find('\n') + 1);
  CHECK(full.size() >= body.size() && full.compare(full.size() - body.size(), body.size(), body) == 0);
  // przekroczenie bufora przy zapisie jednej wielkiej ramki nie psuje stanu
  CHECK(c.dump_used() <= ring.size());
}

TEST(zrzut_z_limitem_konczy_sie_znacznikiem_truncated) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  std::vector<uint8_t> ring(1 << 20);
  Core c;
  c.set_dump_buffer(ring.data(), ring.size());
  feed_chunked(&c, data, 0, 7);
  const size_t limit = 3000;
  DumpCursor cur;
  c.dump_begin(&cur, limit);
  const std::string txt = read_all(c, &cur, 100);
  CHECK(txt.size() <= limit);
  CHECK(txt.size() > limit / 2);
  const std::string tail = "\n#TRUNCATED\n";
  CHECK(txt.size() > tail.size() && txt.compare(txt.size() - tail.size(), tail.size(), tail) == 0);
  const Lines L = parse_dump(txt);
  CHECK_EQ(L.bad, 0u);
  CHECK_EQ(L.truncated, 1u);
  // limit większy niż zrzut: bez znacznika
  DumpCursor c2;
  c.dump_begin(&c2, 10 * 1000 * 1000);
  CHECK_EQ(parse_dump(read_all(c, &c2, 4096)).truncated, 0u);
}

TEST(czyszczenie_zrzutu_nie_gubi_nowszych_zdarzen) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  std::vector<uint8_t> ring(1 << 20);
  Core c;
  c.set_dump_buffer(ring.data(), ring.size());
  const size_t half = data.size() / 2;
  c.feed(data.data(), half, 10);
  DumpCursor cur;
  c.dump_begin(&cur, 0);
  const std::string first = read_all(c, &cur, 4096);
  CHECK(parse_dump(first).records > 0);
  // w międzyczasie (po pobraniu) dochodzą nowe zdarzenia
  c.feed(data.data() + half, data.size() - half, 20);
  c.dump_clear_through(cur);
  DumpCursor c2;
  c.dump_begin(&c2, 0);
  const std::string rest = read_all(c, &c2, 4096);
  CHECK(!rest.empty());
  CHECK(rest.find(" ok ") != std::string::npos);
  // wszystkie linie „rest” mają t_ms >= 20 albo są dokończeniem ramki z pierwszej połowy (t_ms 20 przy dokończeniu)
  CHECK(rest.rfind("20 ", 0) == 0);
  c.dump_clear();
  DumpCursor c3;
  c.dump_begin(&c3, 0);
  CHECK(read_all(c, &c3, 64).empty() && c3.done());
}

TEST(zrzut_bez_bufora_jest_pusty_a_bufor_za_maly_wylacza_zrzut) {
  const auto data = read_bin("fixtures/emulator/down3.bin");
  Core c;
  feed_chunked(&c, data, 0, 1);
  DumpCursor cur;
  c.dump_begin(&cur, 0);
  char b[8];
  CHECK_EQ(c.dump_read(&cur, b, sizeof b), 0u);
  CHECK(cur.done());
  uint8_t tiny[100];
  c.set_dump_buffer(tiny, sizeof tiny);
  CHECK_EQ(c.dump_capacity(), 0u);
}

TEST(bramka_publikacji) {
  PublishGate g;
  g.configure(1000, 5000);
  CHECK(g.due(false, 0));      // pierwsza zawsze
  CHECK(!g.due(true, 500));    // zmiana, ale za wcześnie
  CHECK(g.due(true, 1000));    // zmiana, minął min
  CHECK(!g.due(false, 3000));  // bez zmiany, przed max
  CHECK(g.due(false, 6000));   // bez zmiany, minął max
  CHECK(!g.due(false, 6001));
  PublishGate z;
  z.configure(0, 0);
  CHECK(z.due(false, 0));
  CHECK(z.due(true, 0));         // min 0: każda zmiana od razu
  CHECK(!z.due(false, 999999));  // max 0: nigdy bez zmiany
  PublishGate w;                 // przejście przez zawinięcie uint32
  w.configure(1000, 0);
  CHECK(w.due(false, 0xFFFFFF00u));
  CHECK(!w.due(true, 0xFFFFFF00u + 500u));
  CHECK(w.due(true, 0xFFFFFF00u + 1500u));
}

TEST(nazwy_stanow) {
  CHECK(std::strcmp(device_state_name(3), "working") == 0);
  CHECK(std::strcmp(device_state_name(11), "other") == 0);
  CHECK(device_state_name(12) == nullptr);
}

TEST(smieci_i_urwane_ramki_nie_psuja_modelu) {
  Core c;
  std::vector<uint8_t> noise(5000);
  uint32_t x = 12345;
  for (auto& b : noise) {
    x = x * 1664525u + 1013904223u;
    b = static_cast<uint8_t>(x >> 24);
  }
  std::vector<uint8_t> ring(1 << 16);
  c.set_dump_buffer(ring.data(), ring.size());
  feed_chunked(&c, noise, 13, 1);
  double v;
  CHECK(!c.get_metric(metric_temperature(0), 1, &v));
  CHECK(!c.get_regdata(1, 1, &v));
  DumpCursor cur;
  c.dump_begin(&cur, 0);
  CHECK_EQ(parse_dump(read_all(c, &cur, 777)).bad, 0u);
}

TEST(poll_core_domyslnie_pasywny_take_tx_zawsze_zero) {
  Core c;
  CHECK(!c.polling_enabled());
  CHECK(std::strcmp(c.polling_state_text(), "passive") == 0);
  uint8_t tx[plumframe::kPollMaxTxFrame];
  for (uint32_t t = 0; t < 200000; t += 1000) CHECK_EQ(c.take_tx(tx, sizeof tx, t), static_cast<size_t>(0));
}

TEST(poll_core_nadana_ramka_trafia_do_zrzutu_jako_komentarz_TX) {
  Core c;
  std::vector<uint8_t> ring(1 << 14);
  c.set_dump_buffer(ring.data(), ring.size());
  c.enable_polling(0, 1000);
  uint8_t tx[plumframe::kPollMaxTxFrame];
  CHECK_EQ(c.take_tx(tx, sizeof tx, 500), static_cast<size_t>(0));  // okno nasłuchu
  CHECK(std::strcmp(c.polling_state_text(), "listening") == 0);
  const size_t n = c.take_tx(tx, sizeof tx, 1000);
  CHECK_EQ(n, plumframe::kMinFrameSize);  // StartMaster: pusty ładunek
  CHECK_EQ(tx[0], 0x68);
  CHECK(std::strcmp(c.polling_state_text(), "active") == 0);
  CHECK_EQ(c.take_tx(tx, plumframe::kPollMaxTxFrame - 1, 6000), static_cast<size_t>(0));  // za mały bufor
  DumpCursor cur;
  c.dump_begin(&cur, 0);
  const std::string text = read_all(c, &cur, 64);
  CHECK(text.find("#TX 1000 68") != std::string::npos);
  CHECK_EQ(parse_dump(text).bad, 0u);  // czytnik zrzutu pomija linię #TX
}

TEST(poll_core_obca_ramka_0x56_blokuje_i_widac_to_w_stanie) {
  Core c;
  c.enable_polling(0, 1000);
  uint8_t f[plumframe::kMinFrameSize];
  const size_t n = plumframe::build_frame(f, sizeof f, 0x45, 0x56, 48, 5, 25, nullptr, 0);
  CHECK_EQ(n, plumframe::kMinFrameSize);
  c.feed(f, n, 100);
  CHECK(c.polling_state() == plumframe::PollState::BlockedEcoNet);
  CHECK(std::strcmp(c.polling_state_text(), "blocked_econet") == 0);
  uint8_t tx[plumframe::kPollMaxTxFrame];
  CHECK_EQ(c.take_tx(tx, sizeof tx, 100000), static_cast<size_t>(0));
}

int main() { return minitest::run_all(); }

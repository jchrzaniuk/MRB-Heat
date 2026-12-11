#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "emit.h"
#include "minitest.h"
#include "plumframe/dump.h"
#include "plumframe/frame.h"
#include "plumframe/frame_types.h"
#include "plumframe/program_version.h"
#include "plumframe/regulator_data.h"
#include "plumframe/regulator_data_schema.h"
#include "plumframe/sensor_data.h"

using namespace plumframe;

namespace {

struct Seen {
  Status status;
  size_t total_len;
  size_t raw_len;
  uint8_t type;
  std::string payload;
  std::string payload_raw;  // raw_len bajtów zdarzenia
  uint32_t t_ms;
  bool cont, more;
};
struct Collector {
  std::vector<Seen> ev;
};
void collect(void* ctx, const Event& e) {
  Seen s;
  s.status = e.status;
  s.total_len = e.total_len;
  s.raw_len = e.raw_len;
  s.type = e.frame.frame_type;
  s.payload_raw.assign(reinterpret_cast<const char*>(e.raw), e.raw_len);
  s.payload.assign(reinterpret_cast<const char*>(e.frame.payload ? e.frame.payload : e.raw), e.status == Status::Ok ? e.frame.payload_len : 0);
  s.t_ms = e.t_ms;
  s.cont = e.junk_cont;
  s.more = e.junk_more;
  static_cast<Collector*>(ctx)->ev.push_back(s);
}

std::vector<uint8_t> frame(uint8_t type, const std::vector<uint8_t>& payload, uint8_t rcpt = 0x56) {
  std::vector<uint8_t> buf(payload.size() + kMinFrameSize);
  size_t n = build_frame(buf.data(), buf.size(), rcpt, 0x45, 48, 5, type, payload.data(), payload.size());
  buf.resize(n);
  return buf;
}
void cat(std::vector<uint8_t>& a, const std::vector<uint8_t>& b) { a.insert(a.end(), b.begin(), b.end()); }

std::vector<uint8_t> unhex(const char* h) {
  std::vector<uint8_t> o;
  auto v = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
  for (size_t i = 0; h[i] && h[i + 1]; i += 2) o.push_back(static_cast<uint8_t>(v(h[i]) * 16 + v(h[i + 1])));
  return o;
}

}  // namespace

TEST(frame_roundtrip) {
  Collector c;
  Parser p(collect, &c);
  auto f = frame(53, {1, 2, 3});
  CHECK_EQ(f.size(), 13u);
  CHECK_EQ(f[1], 13);
  p.feed(f.data(), f.size(), 42);
  CHECK_EQ(c.ev.size(), 1u);
  CHECK(c.ev[0].status == Status::Ok);
  CHECK_EQ(c.ev[0].type, 53);
  CHECK_EQ(c.ev[0].payload.size(), 3u);
  CHECK_EQ(c.ev[0].t_ms, 42u);
  CHECK_EQ(p.stats().frames_ok, 1u);
  CHECK_EQ(p.stats().errors(), 0u);
  CHECK_EQ(p.pending(), 0u);
}

TEST(frame_fields) {
  Frame fr;
  auto f = frame(192, {9});
  CHECK(parse_frame(f.data(), f.size(), &fr) == Status::Ok);
  CHECK_EQ(fr.recipient, 0x56);
  CHECK_EQ(fr.sender, 0x45);
  CHECK_EQ(fr.sender_type, 48);
  CHECK_EQ(fr.econet_version, 5);
  CHECK_EQ(fr.frame_type, 192);
  CHECK_EQ(fr.payload_len, 1u);
  CHECK_EQ(fr.payload[0], 9);
}

TEST(bad_crc_then_good) {
  Collector c;
  Parser p(collect, &c);
  auto bad = frame(8, {1, 2, 3});
  bad[bad.size() - 2] ^= 0xFF;
  auto good = frame(53, {7});
  std::vector<uint8_t> s = bad;
  cat(s, good);
  p.feed(s.data(), s.size());
  p.flush();
  // crc, potem bajty złej ramki po 0x68 jako śmieci (brak 0x68 w środku), potem dobra
  CHECK(c.ev.front().status == Status::Crc);
  CHECK_EQ(c.ev.front().total_len, bad.size());
  CHECK(c.ev.back().status == Status::Ok);
  CHECK_EQ(p.stats().err_crc, 1u);
  CHECK_EQ(p.stats().frames_ok, 1u);
  CHECK_EQ(p.stats().err_junk, 1u);
  CHECK_EQ(p.stats().bytes_junk, bad.size() - 1);
}

TEST(missing_end) {
  Collector c;
  Parser p(collect, &c);
  auto bad = frame(8, {1});
  bad.back() = 0x17;
  p.feed(bad.data(), bad.size());
  CHECK(c.ev.at(0).status == Status::End);
  CHECK_EQ(p.stats().err_end, 1u);
}

TEST(bad_length) {
  Collector c;
  Parser p(collect, &c);
  auto f = frame(8, {1, 2, 3, 4});
  f[1] = 5;  // za mało
  p.feed(f.data(), f.size());
  CHECK(c.ev.at(0).status == Status::Len);
  CHECK_EQ(c.ev.at(0).total_len, 1u);
  f = frame(8, {1, 2, 3, 4});
  f[1] = 0xFF;
  f[2] = 0xFF;  // za dużo
  p.feed(f.data(), f.size());
  CHECK_EQ(p.stats().err_len, 2u);
}

TEST(max_size_boundary) {
  // Ramka o maksymalnym rozmiarze przechodzi, o 1 bajt większa to błąd długości.
  std::vector<uint8_t> big(kMaxFrameSize - kMinFrameSize, 0x11);
  auto f = frame(8, big);
  CHECK_EQ(f.size(), kMaxFrameSize);
  Collector c;
  Parser p(collect, &c);
  p.feed(f.data(), f.size());
  CHECK(c.ev.at(0).status == Status::Ok);
  std::vector<uint8_t> toobig(kMaxFrameSize - kMinFrameSize + 1, 0x11);
  auto g = frame(8, toobig);
  c.ev.clear();
  p.feed(g.data(), g.size());
  CHECK(c.ev.at(0).status == Status::Len);
}

TEST(junk_between_frames_and_flush) {
  Collector c;
  Parser p(collect, &c);
  std::vector<uint8_t> s = {1, 2, 3};
  cat(s, frame(8, {1}));
  cat(s, {9, 9});
  cat(s, frame(53, {2}));
  cat(s, {5, 5, 5, 5});
  p.feed(s.data(), s.size());
  // Ostatnia seria czeka na flush (nie wiadomo, czy się skończyła).
  CHECK_EQ(c.ev.size(), 4u);
  p.flush();
  CHECK_EQ(c.ev.size(), 5u);
  CHECK(c.ev[0].status == Status::Junk);
  CHECK_EQ(c.ev[0].total_len, 3u);
  CHECK(c.ev[1].status == Status::Ok);
  CHECK(c.ev[2].status == Status::Junk);
  CHECK(c.ev[3].status == Status::Ok);
  CHECK(c.ev[4].status == Status::Junk);
  CHECK_EQ(c.ev[4].total_len, 4u);
  CHECK_EQ(p.stats().err_junk, 3u);
  CHECK_EQ(p.stats().bytes_junk, 9u);
  CHECK_EQ(p.stats().bytes_in, s.size());
}

TEST(long_junk_comes_out_in_full_chunks) {
  // 1 seria = kilka zdarzeń o stałych granicach, 1 błąd w statystykach, nic nie ginie.
  for (size_t total : {size_t(1), kJunkChunk - 1, kJunkChunk, kJunkChunk + 1, 2 * kJunkChunk, size_t(500)}) {
    for (size_t feed_chunk : {size_t(0), size_t(1), size_t(7), size_t(100)}) {
      Collector c;
      Parser p(collect, &c);
      std::vector<uint8_t> j(total);
      for (size_t i = 0; i < total; ++i) j[i] = static_cast<uint8_t>(i % 251 == 0x68 ? 1 : i % 251);
      const size_t step = feed_chunk == 0 ? total : feed_chunk;
      for (size_t off = 0; off < total; off += step) p.feed(j.data() + off, total - off < step ? total - off : step);
      p.flush();
      const size_t expected_events = (total + kJunkChunk - 1) / kJunkChunk;
      CHECK_EQ(c.ev.size(), expected_events);
      size_t sum = 0;
      std::string all;
      for (size_t i = 0; i < c.ev.size(); ++i) {
        CHECK(c.ev[i].status == Status::Junk);
        CHECK_EQ(c.ev[i].cont, i > 0);
        CHECK_EQ(c.ev[i].more, i + 1 < c.ev.size());
        CHECK_EQ(c.ev[i].total_len, c.ev[i].raw_len);
        CHECK(c.ev[i].total_len >= 1 && c.ev[i].total_len <= kJunkChunk);
        if (i + 1 < c.ev.size()) CHECK_EQ(c.ev[i].total_len, kJunkChunk);
        sum += c.ev[i].total_len;
        all += c.ev[i].payload_raw;
      }
      CHECK_EQ(sum, total);
      CHECK(all == std::string(reinterpret_cast<const char*>(j.data()), total));
      CHECK_EQ(p.stats().err_junk, 1u);
      CHECK_EQ(p.stats().bytes_junk, total);
    }
  }
}

TEST(frame_hidden_inside_corrupted_frame_is_recovered) {
  // Zły nagłówek (rozmiar duży), a w środku pełna dobra ramka.
  auto inner = frame(53, {1, 2});
  std::vector<uint8_t> s = {0x68, 0xF0, 0x00, 0x56, 0x45, 48, 5, 8};
  cat(s, inner);
  Collector c;
  Parser p(collect, &c);
  p.feed(s.data(), s.size());
  CHECK_EQ(p.stats().frames_ok, 0u);  // ramka zewnętrzna 240 B jeszcze czeka na bajty
  std::vector<uint8_t> pad(240, 0x20);
  p.feed(pad.data(), pad.size());
  CHECK_EQ(p.stats().frames_ok, 1u);
}

TEST(byte_by_byte_equals_whole) {
  std::vector<uint8_t> s = {0xAA};
  cat(s, frame(8, {1, 2, 3}));
  auto bad = frame(53, {4, 5});
  bad[bad.size() - 2] ^= 1;
  cat(s, bad);
  cat(s, frame(192, {}));
  Collector a, b;
  Parser pa(collect, &a), pb(collect, &b);
  pa.feed(s.data(), s.size());
  pa.flush();
  for (uint8_t x : s) pb.feed(&x, 1);
  pb.flush();
  CHECK_EQ(a.ev.size(), b.ev.size());
  for (size_t i = 0; i < a.ev.size() && i < b.ev.size(); ++i) {
    CHECK(a.ev[i].status == b.ev[i].status);
    CHECK_EQ(a.ev[i].total_len, b.ev[i].total_len);
  }
}

TEST(reset_drops_partial_frame) {
  Collector c;
  Parser p(collect, &c);
  auto f = frame(8, {1, 2, 3});
  p.feed(f.data(), 6);
  CHECK_EQ(p.pending(), 6u);
  p.reset();
  CHECK_EQ(p.pending(), 0u);
  p.feed(f.data(), f.size());
  CHECK_EQ(p.stats().frames_ok, 1u);
}

TEST(dump_format_and_parse) {
  auto f = frame(8, {0xAB, 0xCD});
  char line[kDumpMaxLine];
  size_t n = dump_format_line(line, sizeof line, 12034, Status::Ok, f.data(), f.size());
  CHECK(n > 0);
  CHECK(std::string(line).rfind("12034 ok 68", 0) == 0);
  CHECK_EQ(std::string(line).size(), n);
  CHECK(std::string(line).find("abcd") != std::string::npos);
  uint8_t buf[kMaxFrameSize];
  DumpRecord rec;
  CHECK(dump_parse_line(line, n, &rec, buf, sizeof buf) == DumpParse::Record);
  CHECK_EQ(rec.t_ms, 12034u);
  CHECK(rec.status == Status::Ok);
  CHECK_EQ(rec.raw_len, f.size());
  CHECK(std::memcmp(buf, f.data(), f.size()) == 0);
  CHECK(dump_format_line(line, 10, 1, Status::Ok, f.data(), f.size()) == 0);
}

TEST(dump_parse_rejects_and_skips) {
  uint8_t buf[8];
  DumpRecord rec;
  auto P = [&](const char* s) { return dump_parse_line(s, std::strlen(s), &rec, buf, sizeof buf); };
  CHECK(P("") == DumpParse::Skip);
  CHECK(P("   ") == DumpParse::Skip);
  CHECK(P("# komentarz") == DumpParse::Skip);
  CHECK(P("1 ok 68") == DumpParse::Record);
  CHECK(P("1 ok 68\r") == DumpParse::Record);
  CHECK(P("1 CRC 68") == DumpParse::Error);       // status tylko małymi literami
  CHECK(P("1 ok 6") == DumpParse::Error);         // nieparzysty hex
  CHECK(P("1 ok 6g") == DumpParse::Error);
  CHECK(P("x ok 68") == DumpParse::Error);
  CHECK(P("1 foo 68") == DumpParse::Error);
  CHECK(P("99999999999 ok 68") == DumpParse::Error);  // t_ms poza uint32
  CHECK(P("1 ok 010203040506070809") == DumpParse::Error);  // dłuższe niż bufor (8)
  CHECK(P("1 junk") == DumpParse::Record);       // pusty hex dozwolony
  CHECK_EQ(rec.raw_len, 0u);
}

TEST(dump_roundtrip_through_parser) {
  std::vector<uint8_t> s;
  cat(s, frame(53, {1, 2, 3}));
  auto bad = frame(8, {4});
  bad[bad.size() - 2] ^= 1;
  cat(s, bad);
  cat(s, frame(192, {5}));
  Collector first;
  std::vector<std::string> lines;
  struct Ctx { std::vector<std::string>* l; } ctx{&lines};
  Parser p(
      [](void* c, const Event& e) {
        char line[kDumpMaxLine];
        dump_format_event(line, sizeof line, e);
        static_cast<Ctx*>(c)->l->push_back(line);
      },
      &ctx);
  p.feed(s.data(), s.size());
  p.flush();
  // Odtwarzanie ze zrzutu: tylko linie ok dają wejście parsera.
  Collector second;
  Parser q(collect, &second);
  size_t oks = 0;
  for (const auto& l : lines) {
    uint8_t buf[kMaxFrameSize];
    DumpRecord rec;
    CHECK(dump_parse_line(l.data(), l.size(), &rec, buf, sizeof buf) == DumpParse::Record);
    if (rec.status == Status::Ok) { q.feed(buf, rec.raw_len); ++oks; }
  }
  CHECK_EQ(oks, 2u);
  CHECK_EQ(second.ev.size(), 2u);
  CHECK_EQ(second.ev[0].type, 53);
  CHECK_EQ(second.ev[1].type, 192);
}

TEST(frame_type_names) {
  CHECK(std::string(frame_type_name(53)) == "MESSAGE_SENSOR_DATA");
  CHECK(std::string(frame_type_name(192)) == "RESPONSE_PROGRAM_VERSION");
  CHECK(std::string(frame_type_name(8)) == "MESSAGE_REGULATOR_DATA");
  CHECK(frame_type_name(0) == nullptr);
  CHECK(frame_type_name(255) == nullptr);
  size_t n = 0;
  const FrameTypeName* t = frame_type_table(&n);
  CHECK_EQ(n, 39u);
  for (size_t i = 1; i < n; ++i) CHECK(t[i - 1].type < t[i].type);
}

TEST(program_version_decode) {
  auto p = unhex("FFFF057A0000000001000000000056");
  ProgramVersion v;
  CHECK(decode_program_version(p.data(), p.size(), &v));
  CHECK_EQ(v.struct_tag[0], 0xFF);
  CHECK_EQ(v.struct_version, 5);
  CHECK_EQ(v.device_id[0], 0x7A);
  CHECK_EQ(v.software[0], 1);
  CHECK_EQ(v.software[1], 0);
  CHECK_EQ(v.software[2], 0);
  CHECK_EQ(v.last_byte, 0x56);
  for (size_t n = 0; n < p.size(); ++n) {
    CHECK(!decode_program_version(p.data(), n, &v));
    CHECK(!v.present);
  }
  p.push_back(0xEE);  // nadmiar ignorowany
  CHECK(decode_program_version(p.data(), p.size(), &v));
}

namespace {
// Wektor full_sensor_data z PyPlumIO (tests/fixtures/pyplumio/sensor_data.json).
const char* kFullSensor =
    "0755f7b15420be5698fa3601003802003901003d18310000000000ff0300000900d012b34101"
    "ffffffff02ffffffff03ffffffff04ffffffff05ffffffff060000000007ffffffff08ffffff"
    "ff29002d800020000000000010000000000000000001120b3a4b01ffffffff120a4801022800"
    "05020300002e42000048420200000e420000000005ffffffff28000800ffffffff28000800ff"
    "ffffff28000800ffffffff280008000000a04128000800";
}

TEST(sensor_data_full_vector) {
  auto p = unhex(kFullSensor);
  CHECK_EQ(p.size(), 175u);
  SensorData d;
  CHECK(decode_sensor_data(p.data(), p.size(), &d));
  CHECK(d.complete);
  CHECK(d.frame_versions_present);
  CHECK_EQ(d.frame_versions_count, 7);
  CHECK_EQ(d.frame_versions[0].frame_type, 0x55);
  CHECK_EQ(d.frame_versions[0].version, 45559);
  CHECK(d.state.present);
  CHECK_EQ(d.state.value, 0);
  CHECK(d.output_flags.present);
  CHECK(d.output_flags.value & kFlagHeatingPump);
  CHECK(!(d.output_flags.value & kFlagSolarPump));
  CHECK(!d.output(0));
  CHECK(d.has_temperature(0));
  CHECK(std::fabs(d.temperatures[0] - 22.384185791015625f) < 1e-6f);
  CHECK_EQ(d.statuses[0], 41);
  CHECK(d.has_status(3));
  CHECK_EQ(d.statuses[3], 128);
  CHECK_EQ(d.boiler_load.value, 16);
  CHECK_EQ(d.fuel_level.value, 32);
  CHECK(d.modules_present);
  CHECK(d.modules[0].present && d.modules[0].has_vendor);
  CHECK_EQ(d.modules[0].major, 18);
  CHECK_EQ(d.modules[0].vendor_code, 'K');
  CHECK(!d.modules[1].present);
  CHECK(d.modules[5].present);
  CHECK(d.lambda_present);
  CHECK_EQ(d.lambda_state, 1);
  CHECK(std::fabs(d.lambda_level - 4.0f) < 1e-6f);
  CHECK(d.thermostat_sensors_present);
  CHECK_EQ(d.thermostats_available, 2);
  CHECK_EQ(d.thermostats_connected, 1);
  CHECK(d.thermostat_sensors[0].present && d.thermostat_sensors[0].contacts);
  CHECK(!d.thermostat_sensors[1].present);
  CHECK(d.mixer_sensors_present);
  CHECK_EQ(d.mixers_available, 5);
  CHECK(d.mixer_sensors[4].present);
  CHECK_EQ(d.mixer_sensors[4].target_temp, 40);
}

TEST(sensor_data_truncation_never_fails_hard) {
  auto p = unhex(kFullSensor);
  size_t last_present_fields = 0;
  for (size_t n = 0; n <= p.size(); ++n) {
    SensorData d;
    bool ok = decode_sensor_data(p.data(), n, &d);
    // Ostatnie bajty ostatniego miksera PyPlumIO tylko przeskakuje bez odczytu, więc
    // dekoduje też payload krótszy o kilka bajtów (oracle to potwierdza); tu tylko skrajne przypadki.
    if (n == p.size()) CHECK(ok);
    if (n < p.size() - 8) CHECK(!ok);
    // Prefiks nie może „cofać” pól: liczba obecnych grup rośnie z długością.
    size_t fields = d.frame_versions_present + d.state.present + d.outputs.present +
                    d.output_flags.present + d.pending_alerts.present + d.transmission.present +
                    d.modules_present + d.lambda_present + d.thermostat_sensors_present +
                    d.mixer_sensors_present;
    CHECK(fields >= last_present_fields);
    last_present_fields = fields;
  }
  SensorData d;
  decode_sensor_data(p.data(), 0, &d);
  CHECK(!d.complete && !d.state.present);
}

TEST(sensor_data_emit_json_parses) {
  auto p = unhex(kFullSensor);
  std::string members = pfemit::sensor_result_members(p.data(), p.size());
  CHECK(members.find("\"module_a\":\"18.11.58.K1\"") != std::string::npos);
  CHECK(members.find("\"complete\":true") != std::string::npos);
}

TEST(dump_budget_truncates_with_marker) {
  DumpBudget none(0);
  for (int i = 0; i < 1000; ++i) CHECK(none.admit(50));
  CHECK(!none.truncated());
  DumpBudget b(100);
  size_t used = 0, lines = 0;
  while (b.admit(20)) { used += 21; ++lines; }
  CHECK(b.truncated());
  CHECK(!b.admit(0));  // po odrzuceniu odrzucane są wszystkie
  CHECK_EQ(lines, 4u);  // 4*21 + 11 (znacznik z '\n') = 95 <= 100, piąta by przekroczyła
  CHECK(used + kDumpTruncatedMarkerLen + 1 <= 100);
  CHECK_EQ(b.used(), used);
  DumpBudget tiny(3);  // limit podniesiony do rozmiaru znacznika
  CHECK(!tiny.admit(1));
  CHECK(tiny.truncated());
  uint8_t buf[4];
  DumpRecord rec;
  CHECK(dump_parse_line(kDumpTruncatedMarker, std::strlen(kDumpTruncatedMarker), &rec, buf, sizeof buf) == DumpParse::Truncated);
  CHECK(dump_parse_line("#TRUNCATED\r", 11, &rec, buf, sizeof buf) == DumpParse::Truncated);
  CHECK(dump_parse_line("#TRUNCATED2", 11, &rec, buf, sizeof buf) == DumpParse::Skip);
  CHECK(dump_parse_line("# TRUNCATED", 11, &rec, buf, sizeof buf) == DumpParse::Skip);
}

namespace {
std::vector<uint8_t> schema_payload(std::initializer_list<std::pair<uint8_t, uint16_t>> blocks) {
  std::vector<uint8_t> p = {static_cast<uint8_t>(blocks.size() & 0xFF), static_cast<uint8_t>(blocks.size() >> 8)};
  for (const auto& b : blocks) {
    p.push_back(b.first);
    p.push_back(static_cast<uint8_t>(b.second & 0xFF));
    p.push_back(static_cast<uint8_t>(b.second >> 8));
  }
  return p;
}
// Nagłówek RegulatorData 1.0 z pustą tabelą frame_versions.
std::vector<uint8_t> regdata_head() { return {0x62, 0x64, 0x00, 0x01, 0x00}; }
}  // namespace

TEST(schema_decode_basic_and_errors) {
  auto p = schema_payload({{kTypeUnsignedChar, 1792}, {kTypeBitArray, 1536}, {kTypeFloat, 1024}});
  RegulatorDataSchema s;
  CHECK(decode_regulator_data_schema(p.data(), p.size(), &s) == SchemaStatus::Ok);
  CHECK_EQ(s.size(), 3u);
  CHECK_EQ(s.entries[0].param_id, 1792);
  CHECK_EQ(s.entries[1].type, kTypeBitArray);
  CHECK_EQ(s.entries[2].param_id, 1024);
  for (size_t n = 0; n < p.size(); ++n) {  // każde obcięcie = Truncated i pusty wynik
    CHECK(decode_regulator_data_schema(p.data(), n, &s) == SchemaStatus::Truncated);
    CHECK(s.empty());
  }
  p.push_back(0x55);  // nadmiar ignorowany
  CHECK(decode_regulator_data_schema(p.data(), p.size(), &s) == SchemaStatus::Ok);
  auto bad = schema_payload({{kTypeUnsignedChar, 1}, {17, 2}});
  CHECK(decode_regulator_data_schema(bad.data(), bad.size(), &s) == SchemaStatus::BadType);
  CHECK(s.empty());
  const uint8_t zero[2] = {0, 0};
  CHECK(decode_regulator_data_schema(zero, 2, &s) == SchemaStatus::Ok);
  CHECK(s.empty());
}

TEST(schema_overflow_is_explicit_not_silent) {
  std::vector<uint8_t> p = {static_cast<uint8_t>((kMaxSchemaEntries + 1) & 0xFF), static_cast<uint8_t>((kMaxSchemaEntries + 1) >> 8)};
  for (size_t i = 0; i <= kMaxSchemaEntries; ++i) p.insert(p.end(), {kTypeUnsignedChar, static_cast<uint8_t>(i), 0});
  RegulatorDataSchema s;
  CHECK(decode_regulator_data_schema(p.data(), p.size(), &s) == SchemaStatus::Overflow);
  CHECK(s.empty());
  CHECK_EQ(s.declared, kMaxSchemaEntries + 1);
  p.resize(p.size() - 3);  // dokładnie pojemność mieści się
  p[0] = static_cast<uint8_t>(kMaxSchemaEntries & 0xFF);
  p[1] = static_cast<uint8_t>(kMaxSchemaEntries >> 8);
  CHECK(decode_regulator_data_schema(p.data(), p.size(), &s) == SchemaStatus::Ok);
  CHECK_EQ(s.size(), kMaxSchemaEntries);
}

TEST(schema_update_keeps_previous_on_failure_or_empty) {
  auto good = schema_payload({{kTypeUnsignedChar, 7}});
  RegulatorDataSchema cur;
  CHECK(update_regulator_data_schema(&cur, good.data(), good.size()) == SchemaStatus::Ok);
  CHECK_EQ(cur.size(), 1u);
  const uint8_t zero[2] = {0, 0};
  CHECK(update_regulator_data_schema(&cur, zero, 2) == SchemaStatus::Ok);
  CHECK_EQ(cur.size(), 1u);
  CHECK(update_regulator_data_schema(&cur, good.data(), 3) == SchemaStatus::Truncated);
  CHECK_EQ(cur.entries[0].param_id, 7);
  auto two = schema_payload({{kTypeUnsignedChar, 8}, {kTypeUnsignedChar, 9}});
  CHECK(update_regulator_data_schema(&cur, two.data(), two.size()) == SchemaStatus::Ok);
  CHECK_EQ(cur.size(), 2u);
}

TEST(regdata_decode_types_and_bit_rules) {
  RegulatorDataSchema sch;
  // 9 bitów: pierwszy bajt w całości, dziewiąty bit w następnym; potem UChar (pomija resztę bajtu).
  std::initializer_list<std::pair<uint8_t, uint16_t>> blocks = {
      {kTypeBitArray, 1}, {kTypeBitArray, 2}, {kTypeBitArray, 3}, {kTypeBitArray, 4}, {kTypeBitArray, 5},
      {kTypeBitArray, 6}, {kTypeBitArray, 7}, {kTypeBitArray, 8}, {kTypeBitArray, 9},
      {kTypeUnsignedChar, 10}, {kTypeSignedChar, 11}, {kTypeShort, 12}, {kTypeInt, 13},
      {kTypeFloat, 14}, {kTypeUndefined, 15}, {kTypeString, 16}, {kTypeUnsignedShort, 17}};
  auto sp = schema_payload(blocks);
  CHECK(decode_regulator_data_schema(sp.data(), sp.size(), &sch) == SchemaStatus::Ok);
  std::vector<uint8_t> p = regdata_head();
  p.insert(p.end(), {0xA5, 0x01});  // bity (od najmłodszego): 1,0,1,0,0,1,0,1 | 1
  // Dziewiąty bit leży w bajcie 0x01; UChar po niepełnej serii pomija ten bajt, więc dalej już 42.
  p.push_back(42);
  p.push_back(0xFE);                // SignedChar -2
  p.insert(p.end(), {0x00, 0x80});  // Short -32768
  p.insert(p.end(), {0xFF, 0xFF, 0xFF, 0xFF});  // Int -1
  p.insert(p.end(), {0x00, 0x00, 0xA0, 0x41});  // Float 20.0
  p.insert(p.end(), {'h', 'i', 0});             // String
  p.insert(p.end(), {0x34, 0x12});              // UShort 0x1234
  RegulatorData d;
  CHECK(decode_regulator_data(p.data(), p.size(), &sch, &d));
  CHECK(d.complete && d.version_supported && d.values_present);
  CHECK_EQ(d.values_count, 17u);
  CHECK(d.values[0].b && !d.values[1].b && d.values[2].b && !d.values[3].b && !d.values[4].b && d.values[5].b);
  CHECK(!d.values[6].b && d.values[7].b && d.values[8].b);
  CHECK_EQ(d.values[9].u, 42u);
  CHECK_EQ(d.values[10].i, -2);
  CHECK_EQ(d.values[11].i, -32768);
  CHECK_EQ(d.values[12].i, -1);
  CHECK(d.values[13].f == 20.0);
  CHECK(d.values[14].kind == RegValueKind::None);
  CHECK(d.values[15].kind == RegValueKind::Unhandled);
  CHECK_EQ(d.values[16].u, 0x1234u);
  CHECK_EQ(d.values[16].param_id, 17);
  // każde obcięcie: prefiks, nigdy nie complete (ostatnia wartość czyta 2 bajty)
  for (size_t n = 0; n < p.size(); ++n) {
    CHECK(!decode_regulator_data(p.data(), n, &sch, &d));
    CHECK(d.values_count <= 17u);
  }
}

TEST(regdata_version_and_missing_schema) {
  RegulatorData d;
  const uint8_t v2[4] = {0x62, 0x64, 0x00, 0x02};
  CHECK(decode_regulator_data(v2, 4, nullptr, &d));  // PyPlumIO: ramka poprawna, nic w środku
  CHECK(d.complete && d.version_present && !d.version_supported && !d.frame_versions_present);
  CHECK_EQ(d.version_major, 2);
  CHECK(!decode_regulator_data(v2, 3, nullptr, &d));
  CHECK(!d.version_present);
  std::vector<uint8_t> p = regdata_head();
  p.pop_back();
  p.insert(p.end(), {1, 0x55, 0x01, 0x02});  // frame_versions: {0x55: 0x0201}
  CHECK(decode_regulator_data(p.data(), p.size(), nullptr, &d));
  CHECK(d.complete && d.schema_missing && !d.values_present);
  CHECK_EQ(d.frame_versions_count, 1);
  CHECK_EQ(d.frame_versions[0].version, 0x0201);
  RegulatorDataSchema empty;
  CHECK(decode_regulator_data(p.data(), p.size(), &empty, &d));
  CHECK(d.schema_missing);
  CHECK(!decode_regulator_data(p.data(), p.size() - 1, nullptr, &d));  // urwane frame_versions
  CHECK(!d.frame_versions_present);
}

TEST(regdata_string_without_terminator_overshoots_like_pyplumio) {
  RegulatorDataSchema sch;
  auto sp = schema_payload({{kTypeString, 1}, {kTypeUndefined, 2}, {kTypeUnsignedChar, 3}});
  decode_regulator_data_schema(sp.data(), sp.size(), &sch);
  std::vector<uint8_t> p = regdata_head();
  p.insert(p.end(), {'a', 'b'});  // brak zera: String zjada resztę, offset = len + 1
  RegulatorData d;
  CHECK(!decode_regulator_data(p.data(), p.size(), &sch, &d));  // UChar nie ma bajtu
  CHECK_EQ(d.values_count, 2u);  // String i Undefined (rozmiar 0) przeszły
  CHECK(d.values[0].kind == RegValueKind::Unhandled);
}

TEST(regdata_sizes_report) {
  CHECK(sizeof(RegValue) == 16);
  std::printf("  sizeof(RegulatorDataSchema)=%zu sizeof(RegulatorData)=%zu sizeof(RegValue)=%zu kMaxSchemaEntries=%zu\n",
              sizeof(RegulatorDataSchema), sizeof(RegulatorData), sizeof(RegValue), kMaxSchemaEntries);
}

TEST(buffer_is_fixed_and_small) {
  CHECK(sizeof(Parser) < kMaxFrameSize + 200);
  std::printf("  sizeof(Parser)=%zu sizeof(SensorData)=%zu sizeof(ProgramVersion)=%zu kMaxFrameSize=%zu\n",
              sizeof(Parser), sizeof(SensorData), sizeof(ProgramVersion), kMaxFrameSize);
}

int main() { return minitest::run_all(); }

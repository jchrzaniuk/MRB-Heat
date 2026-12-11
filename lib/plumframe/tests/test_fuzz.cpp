// Test fuzz-podobny: losowe bajty i strumienie pocięte na kawałki dają te same
// zdarzenia co feed() w całości; dekodery czytają tylko w granicach bufora.
// Parser jest na stercie bez zapasu za obiektem, a payloady do dekoderów leżą
// w buforach o dokładnym rozmiarze, więc ASan (-DPLUMFRAME_SANITIZE=ON) wykrywa
// każdy odczyt/zapis poza nimi.
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "minitest.h"
#include "plumframe/frame.h"
#include "plumframe/program_version.h"
#include "plumframe/regulator_data.h"
#include "plumframe/regulator_data_schema.h"
#include "plumframe/sensor_data.h"

using namespace plumframe;

namespace {

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed ? seed : 1) {}
  uint32_t next() {
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  uint32_t below(uint32_t n) { return next() % n; }
};

struct Rec {
  Status status;
  size_t total_len;
  std::string raw;  // raw_len bajtów
  std::string payload;
  uint8_t type, recipient, sender, sender_type, version;
  bool operator==(const Rec& o) const {
    return status == o.status && total_len == o.total_len && raw == o.raw && payload == o.payload &&
           type == o.type && recipient == o.recipient && sender == o.sender &&
           sender_type == o.sender_type && version == o.version;
  }
};
struct Sink {
  std::vector<Rec> v;
};
void on_event(void* ctx, const Event& e) {
  Rec r;
  r.status = e.status;
  r.total_len = e.total_len;
  r.raw.assign(reinterpret_cast<const char*>(e.raw), e.raw_len);
  if (e.status == Status::Ok) {
    r.payload.assign(reinterpret_cast<const char*>(e.frame.payload), e.frame.payload_len);
    r.type = e.frame.frame_type; r.recipient = e.frame.recipient; r.sender = e.frame.sender;
    r.sender_type = e.frame.sender_type; r.version = e.frame.econet_version;
  } else {
    r.type = r.recipient = r.sender = r.sender_type = r.version = 0;
  }
  static_cast<Sink*>(ctx)->v.push_back(r);
}

std::vector<uint8_t> valid_frame(Rng& rng) {
  std::vector<uint8_t> payload(rng.below(60));
  for (auto& b : payload) b = static_cast<uint8_t>(rng.next());
  uint8_t buf[kMaxFrameSize];
  size_t n = build_frame(buf, sizeof buf, static_cast<uint8_t>(rng.next()), static_cast<uint8_t>(rng.next()),
                         48, 5, static_cast<uint8_t>(rng.next()), payload.data(), payload.size());
  return std::vector<uint8_t>(buf, buf + n);
}

// Strumień: ramki, uszkodzone ramki, śmieci (z 0x68 i bez), duże i zmyślone nagłówki.
std::vector<uint8_t> random_stream(Rng& rng, size_t parts) {
  std::vector<uint8_t> s;
  for (size_t i = 0; i < parts; ++i) {
    switch (rng.below(6)) {
      case 0: case 1: { auto f = valid_frame(rng); s.insert(s.end(), f.begin(), f.end()); break; }
      case 2: {  // uszkodzona suma lub koniec
        auto f = valid_frame(rng);
        if (rng.below(2)) f[f.size() - 2] ^= static_cast<uint8_t>(1 + rng.below(255));
        else f[f.size() - 1] = static_cast<uint8_t>(rng.below(256));
        s.insert(s.end(), f.begin(), f.end());
        break;
      }
      case 3: {  // czyste losowe bajty
        size_t n = rng.below(40);
        for (size_t k = 0; k < n; ++k) s.push_back(static_cast<uint8_t>(rng.next()));
        break;
      }
      case 4: {  // fałszywy nagłówek o dowolnym rozmiarze
        s.push_back(0x68); s.push_back(static_cast<uint8_t>(rng.next())); s.push_back(static_cast<uint8_t>(rng.below(8)));
        size_t n = rng.below(12);
        for (size_t k = 0; k < n; ++k) s.push_back(static_cast<uint8_t>(rng.next()));
        break;
      }
      default: {  // ramka obcięta w środku
        auto f = valid_frame(rng);
        f.resize(rng.below(static_cast<uint32_t>(f.size())) + 1);
        s.insert(s.end(), f.begin(), f.end());
      }
    }
  }
  return s;
}

std::vector<Rec> run(const std::vector<uint8_t>& s, Rng* chunker, size_t max_chunk, Stats* stats) {
  // Parser na stercie, wskaźnik do wejścia w buforze o dokładnym rozmiarze (ASan).
  std::unique_ptr<Sink> sink(new Sink);
  std::unique_ptr<Parser> p(new Parser(on_event, sink.get()));
  std::unique_ptr<uint8_t[]> exact(new uint8_t[s.size() ? s.size() : 1]);
  if (!s.empty()) std::memcpy(exact.get(), s.data(), s.size());
  size_t off = 0;
  while (off < s.size()) {
    size_t n = chunker ? 1 + chunker->below(static_cast<uint32_t>(max_chunk)) : s.size();
    if (n > s.size() - off) n = s.size() - off;
    p->feed(exact.get() + off, n);
    off += n;
  }
  p->flush();
  *stats = p->stats();
  return sink->v;
}

bool same_stats(const Stats& a, const Stats& b) {
  return a.frames_ok == b.frames_ok && a.err_crc == b.err_crc && a.err_end == b.err_end &&
         a.err_len == b.err_len && a.err_junk == b.err_junk && a.bytes_in == b.bytes_in &&
         a.bytes_junk == b.bytes_junk;
}

}  // namespace

TEST(chunked_equals_whole_on_random_streams) {
  Rng rng(0x1234567);
  const size_t chunk_sizes[] = {1, 2, 3, 7, 16, 64, 500, 1500};
  for (int iter = 0; iter < 400; ++iter) {
    auto s = random_stream(rng, 1 + rng.below(30));
    Stats whole_stats;
    auto whole = run(s, nullptr, 0, &whole_stats);
    // Każdy bajt wejścia ma trafić do ramki, błędu albo śmieci albo czekać w buforze.
    for (size_t cs : chunk_sizes) {
      Rng chunker(iter * 31 + cs);
      Stats st;
      auto parts = run(s, &chunker, cs, &st);
      CHECK(parts == whole);
      CHECK(same_stats(st, whole_stats));
      if (!(parts == whole)) return;
    }
  }
}

TEST(pure_random_bytes) {
  Rng rng(99);
  for (int iter = 0; iter < 300; ++iter) {
    std::vector<uint8_t> s(rng.below(3000));
    for (auto& b : s) b = rng.below(4) == 0 ? 0x68 : static_cast<uint8_t>(rng.next());
    Stats a, b;
    Rng chunker(iter);
    auto whole = run(s, nullptr, 0, &a);
    auto parts = run(s, &chunker, 40, &b);
    CHECK(whole == parts);
    CHECK(same_stats(a, b));
    for (const Rec& r : whole) {
      CHECK(r.raw.size() <= kMaxFrameSize);
      if (r.status == Status::Ok) {
        CHECK_EQ(r.payload.size() + kMinFrameSize, r.total_len);
      }
    }
  }
}

TEST(valid_frames_survive_junk_without_start_byte) {
  Rng rng(5);
  for (int iter = 0; iter < 200; ++iter) {
    std::vector<uint8_t> s;
    std::vector<std::vector<uint8_t>> sent;
    size_t frames = 1 + rng.below(12);
    for (size_t i = 0; i < frames; ++i) {
      size_t junk = rng.below(20);
      for (size_t k = 0; k < junk; ++k) {
        uint8_t b = static_cast<uint8_t>(rng.next());
        s.push_back(b == 0x68 ? 0x69 : b);
      }
      auto f = valid_frame(rng);
      sent.push_back(f);
      s.insert(s.end(), f.begin(), f.end());
    }
    Stats st;
    Rng chunker(iter);
    auto got = run(s, &chunker, 25, &st);
    size_t oks = 0;
    for (const Rec& r : got) {
      if (r.status == Status::Ok) {
        CHECK(oks < sent.size());
        if (oks < sent.size()) CHECK_EQ(r.total_len, sent[oks].size());
        ++oks;
      } else {
        CHECK(r.status == Status::Junk);  // żadnych fałszywych błędów ramek
      }
    }
    CHECK_EQ(oks, frames);
  }
}

namespace {
// Payload w buforze o dokładnym rozmiarze, żeby ASan widział odczyt poza nim.
template <typename F>
void with_exact(const std::vector<uint8_t>& v, F f) {
  std::unique_ptr<uint8_t[]> b(new uint8_t[v.size() ? v.size() : 1]);
  if (!v.empty()) std::memcpy(b.get(), v.data(), v.size());
  f(b.get(), v.size());
}
}  // namespace

TEST(decoders_random_payloads_stay_in_bounds) {
  Rng rng(777);
  for (int iter = 0; iter < 20000; ++iter) {
    std::vector<uint8_t> p(rng.below(260));
    const uint32_t mode = rng.below(3);
    for (auto& b : p) b = mode == 0 ? static_cast<uint8_t>(rng.next()) : (mode == 1 ? static_cast<uint8_t>(rng.below(4) == 0 ? 0xFF : rng.below(8)) : 0xFF);
    with_exact(p, [&](const uint8_t* d, size_t n) {
      SensorData s;
      decode_sensor_data(d, n, &s);
      ProgramVersion v;
      decode_program_version(d, n, &v);
      RegulatorDataSchema sch;
      decode_regulator_data_schema(d, n, &sch);
      RegulatorData rd;
      decode_regulator_data(d, n, &sch, &rd);
      decode_regulator_data(d, n, nullptr, &rd);
    });
  }
  CHECK(true);
}

TEST(decoders_every_prefix_of_nasty_payload) {
  // Liczniki termostatów/mikserów 255 i alerty 255: pętle i pominięcia nie mogą wyjść poza dane.
  std::vector<uint8_t> p = {0, 0};  // frame_versions=0, state=0
  p.insert(p.end(), {0, 0, 0, 0, 0, 0, 0, 0});  // outputs, flags
  p.push_back(255);  // temperatures: 255 pozycji
  for (int i = 0; i < 255; ++i) { p.push_back(static_cast<uint8_t>(i)); p.insert(p.end(), {0, 0, 0xA0, 0x41}); }
  p.insert(p.end(), {1, 2, 3, 4});  // statuses
  p.push_back(255);  // alerts 255 -> pomija 255 bajtów
  for (int i = 0; i < 255; ++i) p.push_back(0xFF);
  for (size_t n = 0; n <= p.size(); ++n)
    with_exact(std::vector<uint8_t>(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(n)),
               [&](const uint8_t* d, size_t len) { SensorData s; decode_sensor_data(d, len, &s); });
  CHECK(true);
}

TEST(regdata_random_schema_random_payload_stay_in_bounds) {
  // Losowy poprawny schemat (wszystkie typy, także String/IPv6) + losowy payload w buforze
  // o dokładnym rozmiarze; schemat o pojemność i ponad nią.
  Rng rng(4242);
  for (int iter = 0; iter < 6000; ++iter) {
    const uint32_t n = iter % 50 == 0 ? static_cast<uint32_t>(kMaxSchemaEntries + 1 + rng.below(4))
                                      : rng.below(static_cast<uint32_t>(kMaxSchemaEntries) + 1);
    std::vector<uint8_t> sp = {static_cast<uint8_t>(n & 0xFF), static_cast<uint8_t>(n >> 8)};
    for (uint32_t i = 0; i < n; ++i) {
      sp.push_back(static_cast<uint8_t>(rng.below(kDataTypeCount + (iter % 97 == 0 ? 2 : 0))));
      sp.push_back(static_cast<uint8_t>(rng.next()));
      sp.push_back(static_cast<uint8_t>(rng.next()));
    }
    std::vector<uint8_t> body = {0x62, 0x64, 0x00, 0x01, static_cast<uint8_t>(rng.below(3))};
    for (size_t i = 0; i < body[4]; ++i) body.insert(body.end(), {static_cast<uint8_t>(rng.next()), 1, 0});
    const size_t extra = rng.below(700);
    const uint32_t mode = rng.below(3);
    for (size_t i = 0; i < extra; ++i)
      body.push_back(mode == 0 ? static_cast<uint8_t>(rng.next()) : (mode == 1 ? 0 : (rng.below(8) == 0 ? 0xFF : 0x20)));
    with_exact(sp, [&](const uint8_t* sd, size_t sn) {
      RegulatorDataSchema sch;
      const SchemaStatus st = decode_regulator_data_schema(sd, sn, &sch);
      if (st != SchemaStatus::Ok) CHECK(sch.empty());
      if (n > kMaxSchemaEntries) CHECK(st != SchemaStatus::Ok);
      for (int cut = 0; cut < 3; ++cut) {
        std::vector<uint8_t> b(body.begin(), body.begin() + static_cast<std::ptrdiff_t>(cut == 0 ? body.size() : rng.below(static_cast<uint32_t>(body.size()) + 1)));
        with_exact(b, [&](const uint8_t* d, size_t len) {
          RegulatorData rd;
          const bool ok = decode_regulator_data(d, len, &sch, &rd);
          CHECK(ok == rd.complete);
          CHECK(rd.values_count <= sch.count);
          CHECK(rd.frame_versions_count <= kMaxFrameVersions);
        });
      }
    });
  }
}

int main() { return minitest::run_all(); }

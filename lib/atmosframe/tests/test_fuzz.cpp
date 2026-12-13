// Test fuzz-podobny: losowe bajty i strumienie pocięte na kawałki dają te same
// zdarzenia co feed() w całości. Parser jest na stercie bez zapasu za obiektem, a wejście
// leży w buforze o dokładnym rozmiarze, więc ASan (-DATMOSFRAME_SANITIZE=ON) wykrywa
// każdy odczyt/zapis poza nimi.
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "atmosframe/frame.h"
#include "minitest.h"

using namespace atmosframe;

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
  uint8_t sequence, kind;
  uint32_t address;
  bool junk_cont, junk_more;
  bool operator==(const Rec& o) const {
    return status == o.status && total_len == o.total_len && raw == o.raw && payload == o.payload &&
           sequence == o.sequence && kind == o.kind && address == o.address &&
           junk_cont == o.junk_cont && junk_more == o.junk_more;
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
  r.junk_cont = e.junk_cont;
  r.junk_more = e.junk_more;
  r.sequence = r.kind = 0;
  r.address = 0;
  if (e.status == Status::Ok) {
    r.payload.assign(reinterpret_cast<const char*>(e.frame.payload), e.frame.payload_len);
    r.sequence = e.frame.sequence;
    r.kind = e.frame.kind;
    r.address = e.frame.address;
  }
  static_cast<Sink*>(ctx)->v.push_back(r);
}

std::vector<uint8_t> valid_frame(Rng& rng) {
  static const uint8_t kinds[] = {1, 2, 4, 0xF};
  const uint8_t kind = kinds[rng.below(4)];
  std::vector<uint8_t> payload;
  if (kind == 1 || kind == 2) {
    payload.resize(1 + (rng.below(8) == 0 ? rng.below(256) : rng.below(40)));
    for (auto& b : payload) b = rng.below(6) == 0 ? (rng.below(2) ? 0xEE : 0xBB) : static_cast<uint8_t>(rng.next());
  }
  uint8_t buf[kMaxFrameSize];
  size_t n = build_frame(buf, sizeof buf, static_cast<uint8_t>(rng.below(16)), kind, rng.next() & 0xFFFFFF,
                         payload.data(), payload.size());
  return std::vector<uint8_t>(buf, buf + n);
}

// Strumień: ramki, uszkodzone ramki, śmieci (z EE BB i bez), fałszywe nagłówki.
std::vector<uint8_t> random_stream(Rng& rng, size_t parts) {
  std::vector<uint8_t> s;
  for (size_t i = 0; i < parts; ++i) {
    switch (rng.below(7)) {
      case 0: case 1: { auto f = valid_frame(rng); s.insert(s.end(), f.begin(), f.end()); break; }
      case 2: {  // uszkodzony jeden bajt gdziekolwiek
        auto f = valid_frame(rng);
        f[rng.below(static_cast<uint32_t>(f.size()))] ^= static_cast<uint8_t>(1 + rng.below(255));
        s.insert(s.end(), f.begin(), f.end());
        break;
      }
      case 3: {  // czyste losowe bajty
        size_t n = rng.below(40);
        for (size_t k = 0; k < n; ++k) s.push_back(static_cast<uint8_t>(rng.next()));
        break;
      }
      case 4: {  // fałszywy nagłówek: EE BB + losowe, z dobrym CRC albo bez
        s.push_back(0xEE); s.push_back(0xBB);
        uint8_t h[5];
        for (auto& b : h) b = static_cast<uint8_t>(rng.next());
        s.insert(s.end(), h, h + 5);
        s.push_back(rng.below(2) ? crc8_header(h, 5) : static_cast<uint8_t>(rng.next()));
        size_t n = rng.below(12);
        for (size_t k = 0; k < n; ++k) s.push_back(static_cast<uint8_t>(rng.next()));
        break;
      }
      case 5: {  // ramka obcięta w środku
        auto f = valid_frame(rng);
        f.resize(rng.below(static_cast<uint32_t>(f.size())) + 1);
        s.insert(s.end(), f.begin(), f.end());
        break;
      }
      default: {  // pojedyncze EE / BB
        s.push_back(rng.below(2) ? 0xEE : 0xBB);
      }
    }
  }
  return s;
}

std::vector<Rec> run(const std::vector<uint8_t>& s, Rng* chunker, size_t max_chunk, Stats* stats,
                     std::string* pending) {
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
  pending->assign(reinterpret_cast<const char*>(p->pending_data()), p->pending());
  return sink->v;
}

bool same_stats(const Stats& a, const Stats& b) {
  return a.frames_ok == b.frames_ok && a.err_header_crc == b.err_header_crc &&
         a.err_payload_crc == b.err_payload_crc && a.err_kind == b.err_kind &&
         a.err_junk == b.err_junk && a.bytes_in == b.bytes_in && a.bytes_junk == b.bytes_junk &&
         a.discarded == b.discarded;
}

// Każdy bajt wejścia to: bajt ramki Ok, odrzucony (discarded) albo oczekujący w buforze.
void check_accounting(const std::vector<Rec>& ev, const Stats& st, const std::string& pending) {
  uint64_t ok_bytes = 0;
  for (const Rec& r : ev)
    if (r.status == Status::Ok) ok_bytes += r.total_len;
  CHECK_EQ(ok_bytes + st.discarded + pending.size(), st.bytes_in);
  CHECK_EQ(st.discarded, st.bytes_junk + st.err_header_crc + st.err_payload_crc + st.err_kind);
}

}  // namespace

TEST(chunked_equals_whole_on_random_streams) {
  Rng rng(0x1234567);
  const size_t chunk_sizes[] = {1, 2, 3, 7, 16, 64, 500, 1500};
  for (int iter = 0; iter < 400; ++iter) {
    auto s = random_stream(rng, 1 + rng.below(30));
    Stats whole_stats;
    std::string whole_pending;
    auto whole = run(s, nullptr, 0, &whole_stats, &whole_pending);
    check_accounting(whole, whole_stats, whole_pending);
    for (size_t cs : chunk_sizes) {
      Rng chunker(static_cast<uint64_t>(iter) * 31 + cs);
      Stats st;
      std::string pending;
      auto parts = run(s, &chunker, cs, &st, &pending);
      CHECK(parts == whole);
      CHECK(same_stats(st, whole_stats));
      CHECK(pending == whole_pending);
      if (!(parts == whole)) return;
    }
  }
}

TEST(pure_random_bytes) {
  Rng rng(99);
  for (int iter = 0; iter < 300; ++iter) {
    std::vector<uint8_t> s(rng.below(3000));
    for (auto& b : s) {
      const uint32_t m = rng.below(8);
      b = m == 0 ? 0xEE : (m == 1 ? 0xBB : static_cast<uint8_t>(rng.next()));
    }
    Stats a, b;
    std::string pa, pb;
    Rng chunker(static_cast<uint64_t>(iter));
    auto whole = run(s, nullptr, 0, &a, &pa);
    auto parts = run(s, &chunker, 40, &b, &pb);
    CHECK(whole == parts);
    CHECK(same_stats(a, b));
    CHECK(pa == pb);
    CHECK(pa.size() < kMaxFrameSize);
    check_accounting(whole, a, pa);
    for (const Rec& r : whole) {
      CHECK(r.raw.size() <= kMaxFrameSize);
      if (r.status == Status::Ok) CHECK(r.total_len == r.payload.size() + (r.payload.empty() ? 8 : 10));
    }
  }
}

TEST(valid_frames_survive_junk_without_sync) {
  Rng rng(5);
  for (int iter = 0; iter < 200; ++iter) {
    std::vector<uint8_t> s;
    std::vector<std::vector<uint8_t>> sent;
    size_t frames = 1 + rng.below(12);
    for (size_t i = 0; i < frames; ++i) {
      size_t junk = rng.below(20);
      for (size_t k = 0; k < junk; ++k) {
        uint8_t b = static_cast<uint8_t>(rng.next());
        s.push_back(b == 0xEE ? 0xEF : b);
      }
      auto f = valid_frame(rng);
      sent.push_back(f);
      s.insert(s.end(), f.begin(), f.end());
    }
    Stats st;
    std::string pending;
    Rng chunker(static_cast<uint64_t>(iter));
    auto got = run(s, &chunker, 25, &st, &pending);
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
    CHECK(pending.empty());
  }
}

TEST(parse_frame_random_input_stays_in_bounds) {
  Rng rng(777);
  for (int iter = 0; iter < 20000; ++iter) {
    std::vector<uint8_t> p(rng.below(280));
    for (auto& b : p) b = static_cast<uint8_t>(rng.next());
    if (p.size() >= 8 && rng.below(2)) {  // dobry sync i CRC nagłówka, żeby dojść do payloadu
      p[0] = 0xEE; p[1] = 0xBB;
      p[2] = static_cast<uint8_t>((p[2] & 0xF0) | (rng.below(2) ? 1 : 2));
      if (rng.below(2)) p[6] = static_cast<uint8_t>(p.size() >= 11 ? p.size() - 11 : 0);
      p[7] = crc8_header(p.data() + 2, 5);
    }
    std::unique_ptr<uint8_t[]> b(new uint8_t[p.size() ? p.size() : 1]);
    if (!p.empty()) std::memcpy(b.get(), p.data(), p.size());
    Frame fr;
    (void)parse_frame(b.get(), p.size(), &fr);
    Status st;
    if (p.size() >= 8) (void)frame_size_from_header(b.get(), &st);
  }
}

int main() { return minitest::run_all(); }

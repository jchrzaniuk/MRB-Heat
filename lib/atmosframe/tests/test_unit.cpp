// Testy jednostkowe atmosframe. Wektory CRC i ramek policzył py-atmos-serial 61c5e27
// (pyatmos_serial.protocol.crc / frame.encode_frame).
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "atmosframe/frame.h"
#include "minitest.h"

using namespace atmosframe;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes unhex(const char* s) {
  Bytes b;
  for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
    auto nib = [](char c) { return static_cast<uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
    b.push_back(static_cast<uint8_t>(nib(s[i]) << 4 | nib(s[i + 1])));
  }
  return b;
}

Bytes cat(std::initializer_list<Bytes> parts) {
  Bytes r;
  for (const Bytes& p : parts) r.insert(r.end(), p.begin(), p.end());
  return r;
}

Bytes make(uint8_t seq, uint8_t kind, uint32_t addr, const Bytes& payload) {
  uint8_t buf[kMaxFrameSize];
  size_t n = build_frame(buf, sizeof buf, seq, kind, addr, payload.data(), payload.size());
  return Bytes(buf, buf + n);
}

struct Ev {
  Status status;
  size_t total_len;
  Bytes raw;
  uint8_t seq = 0, kind = 0;
  uint32_t addr = 0;
  Bytes payload;
  bool junk_cont = false, junk_more = false;
};
struct Sink {
  std::vector<Ev> v;
};
void on_event(void* ctx, const Event& e) {
  Ev r;
  r.status = e.status;
  r.total_len = e.total_len;
  r.raw.assign(e.raw, e.raw + e.raw_len);
  r.junk_cont = e.junk_cont;
  r.junk_more = e.junk_more;
  if (e.status == Status::Ok) {
    r.seq = e.frame.sequence;
    r.kind = e.frame.kind;
    r.addr = e.frame.address;
    if (e.frame.payload_len) r.payload.assign(e.frame.payload, e.frame.payload + e.frame.payload_len);
  }
  static_cast<Sink*>(ctx)->v.push_back(r);
}

struct Run {
  Sink sink;
  Parser p{on_event, &sink};
  explicit Run(const Bytes& data, size_t chunk = 0) {
    if (chunk == 0) chunk = data.size() ? data.size() : 1;
    for (size_t off = 0; off < data.size(); off += chunk) {
      size_t n = data.size() - off < chunk ? data.size() - off : chunk;
      p.feed(data.data() + off, n);
    }
    p.flush();
  }
  size_t count(Status s) const {
    size_t c = 0;
    for (const Ev& e : sink.v) c += e.status == s;
    return c;
  }
};

const Bytes kPayload4 = {1, 2, 3, 4};

}  // namespace

TEST(crc8_header_vectors) {
  const char* s = "123456789";
  CHECK_EQ(crc8_header(reinterpret_cast<const uint8_t*>(s), 9), 0x20);
  const uint8_t a[5] = {0, 0, 0, 0, 0};
  CHECK_EQ(crc8_header(a, 5), 0xb2);
  const uint8_t b[5] = {0x11, 0x03, 0x08, 0xc2, 0x04};
  CHECK_EQ(crc8_header(b, 5), 0x94);
  const uint8_t c[5] = {0xff, 0xff, 0xff, 0xff, 0xff};
  CHECK_EQ(crc8_header(c, 5), 0x7e);
  const uint8_t d[5] = {0x01, 0x00, 0x00, 0x10, 0x00};
  CHECK_EQ(crc8_header(d, 5), 0x3a);
  CHECK_EQ(crc8_header(a, 0), 0xff);  // init
}

TEST(crc16_payload_vectors) {
  const char* s = "123456789";
  CHECK_EQ(crc16_payload(reinterpret_cast<const uint8_t*>(s), 9), 0x31c3);
  const uint8_t z[1] = {0};
  CHECK_EQ(crc16_payload(z, 1), 0);
  CHECK_EQ(crc16_payload(z, 0), 0);
  const uint8_t f[4] = {0xff, 0xff, 0xff, 0xff};
  CHECK_EQ(crc16_payload(f, 4), 0x99cf);
  uint8_t r[16];
  for (int i = 0; i < 16; ++i) r[i] = static_cast<uint8_t>(i);
  CHECK_EQ(crc16_payload(r, 16), 0x513d);
}

TEST(build_matches_oracle_vectors) {
  CHECK(make(1, 1, 0x0308C2, kPayload4) == unhex("eebb110308c20359010203040d03"));
  CHECK(make(0xA, 2, 0x05041A, {0x55}) == unhex("eebba205041a002a550a50"));
  CHECK(make(3, 4, 0x0B0001, {}) == unhex("eebb340b0001003e"));
  CHECK(make(0xF, 0xF, 0xFFC0FF, {}) == unhex("eebbffffc0ff0069"));
}

TEST(parse_roundtrip_all_kinds) {
  const uint8_t kinds[] = {1, 2, 4, 0xF};
  for (uint8_t k : kinds) {
    for (uint8_t seq : {0, 7, 15}) {
      Bytes payload;
      if (k == 1 || k == 2) payload = {0xEE, 0xBB, 0x00, 0xFF, seq};
      Bytes f = make(seq, k, 0xABCDEF, payload);
      CHECK_EQ(f.size(), (k == 1 || k == 2) ? 8 + payload.size() + 2 : 8);
      Frame fr;
      CHECK(parse_frame(f.data(), f.size(), &fr) == Status::Ok);
      CHECK_EQ(fr.sequence, seq);
      CHECK_EQ(fr.kind, k);
      CHECK_EQ(fr.address, 0xABCDEF);
      CHECK_EQ(fr.payload_len, payload.size());
      CHECK(payload.empty() || std::memcmp(fr.payload, payload.data(), payload.size()) == 0);
      CHECK(parse_frame(f.data(), f.size(), nullptr) == Status::Ok);
    }
  }
}

TEST(build_limits) {
  uint8_t buf[kMaxFrameSize];
  Bytes p256(256, 0x5A), p257(257, 0x5A);
  CHECK_EQ(build_frame(buf, sizeof buf, 1, 1, 1, p256.data(), 256), kMaxFrameSize);
  CHECK_EQ(kMaxFrameSize, 266);
  CHECK_EQ(buf[6], 255);
  Frame fr;
  CHECK(parse_frame(buf, kMaxFrameSize, &fr) == Status::Ok);
  CHECK_EQ(fr.payload_len, 256);
  CHECK_EQ(build_frame(buf, sizeof buf, 1, 1, 1, p257.data(), 257), 0);
  CHECK_EQ(build_frame(buf, sizeof buf, 1, 1, 1, nullptr, 0), 0);          // 1/2 bez payloadu
  CHECK_EQ(build_frame(buf, sizeof buf, 1, 4, 1, p256.data(), 1), 0);      // 4/F z payloadem
  CHECK_EQ(build_frame(buf, sizeof buf, 16, 1, 1, p256.data(), 1), 0);     // sekwencja > 15
  CHECK_EQ(build_frame(buf, sizeof buf, 1, 1, 0x1000000, p256.data(), 1), 0);
  CHECK_EQ(build_frame(buf, sizeof buf, 1, 3, 1, p256.data(), 1), 0);      // zły rodzaj
  CHECK_EQ(build_frame(buf, 10, 1, 1, 1, p256.data(), 1), 0);              // nie mieści się (11 B)
  CHECK_EQ(build_frame(buf, 11, 1, 1, 1, p256.data(), 1), 11);
  CHECK_EQ(build_frame(buf, 7, 1, 4, 1, nullptr, 0), 0);
}

TEST(parse_frame_error_kinds) {
  Bytes good = make(1, 1, 0x0308C2, kPayload4);
  Frame fr;
  Bytes b = good;
  b[4] ^= 1;  // adres zmieniony, CRC nagłówka nie
  CHECK(parse_frame(b.data(), b.size(), &fr) == Status::HeaderCrc);
  b = good;
  b[7] ^= 1;
  CHECK(parse_frame(b.data(), b.size(), &fr) == Status::HeaderCrc);
  // zły rodzaj przy dobrym CRC nagłówka
  for (uint8_t kind : {0, 3, 5, 6, 0xE}) {
    b = good;
    b[2] = static_cast<uint8_t>((b[2] & 0xF0) | kind);
    b[7] = crc8_header(b.data() + 2, 5);
    CHECK(parse_frame(b.data(), b.size(), &fr) == Status::Kind);
  }
  b = good;
  b[b.size() - 1] ^= 0x10;
  CHECK(parse_frame(b.data(), b.size(), &fr) == Status::PayloadCrc);
  b = good;
  b[8] ^= 0x01;
  CHECK(parse_frame(b.data(), b.size(), &fr) == Status::PayloadCrc);
  // nie-ramka: za krótko, brak sync, zła długość
  CHECK(parse_frame(good.data(), 7, &fr) == Status::Junk);
  CHECK(parse_frame(good.data(), 0, &fr) == Status::Junk);
  b = good;
  b[1] = 0xBA;
  CHECK(parse_frame(b.data(), b.size(), &fr) == Status::Junk);
  CHECK(parse_frame(good.data(), good.size() - 1, &fr) == Status::Junk);
  b = good;
  b.push_back(0);
  CHECK(parse_frame(b.data(), b.size(), &fr) == Status::Junk);
}

TEST(header_only_kinds_ignore_length_field) {
  // 4 i F mają 8 bajtów niezależnie od bajtu długości (jak w py-atmos-serial).
  Bytes f = unhex("eebb540b00017700");
  f[7] = crc8_header(f.data() + 2, 5);
  Frame fr;
  CHECK(parse_frame(f.data(), f.size(), &fr) == Status::Ok);
  CHECK_EQ(fr.payload_len, 0);
  CHECK(fr.payload == nullptr);
  Run r(cat({f, make(2, 1, 5, kPayload4)}));
  CHECK_EQ(r.count(Status::Ok), 2);
  CHECK_EQ(r.p.stats().discarded, 0);
}

TEST(status_names_roundtrip) {
  const Status all[] = {Status::Ok, Status::HeaderCrc, Status::PayloadCrc, Status::Kind, Status::Junk};
  for (Status s : all) {
    Status back = Status::Ok;
    const char* n = status_name(s);
    CHECK(status_from_name(n, std::strlen(n), &back));
    CHECK(back == s);
  }
  Status x;
  CHECK(!status_from_name("crc", 3, &x));
  CHECK(!status_from_name("ok", 1, &x));
  CHECK(std::strcmp(status_name(Status::HeaderCrc), "header_crc") == 0);
}

TEST(parser_clean_stream_and_empty_input) {
  Bytes s = cat({make(1, 1, 0x0308C2, kPayload4), make(2, 2, 0x05041A, {9}), make(3, 4, 0x0B0001, {}),
                 make(4, 0xF, 0xFFC0FF, {})});
  for (size_t chunk : {size_t(0), size_t(1), size_t(3), size_t(1000)}) {
    Run r(s, chunk);
    CHECK_EQ(r.sink.v.size(), 4);
    CHECK_EQ(r.p.stats().frames_ok, 4);
    CHECK_EQ(r.p.stats().bytes_in, s.size());
    CHECK_EQ(r.p.stats().discarded, 0);
    CHECK_EQ(r.p.stats().errors(), 0);
    CHECK_EQ(r.p.pending(), 0);
    if (r.sink.v.size() == 4) {
      CHECK_EQ(r.sink.v[0].addr, 0x0308C2);
      CHECK(r.sink.v[0].payload == kPayload4);
      CHECK_EQ(r.sink.v[1].kind, 2);
      CHECK_EQ(r.sink.v[2].seq, 3);
      CHECK_EQ(r.sink.v[3].kind, 0xF);
    }
  }
  Run e(Bytes{});
  CHECK(e.sink.v.empty());
  CHECK_EQ(e.p.stats().bytes_in, 0);
}

TEST(header_crc_error_discards_one_byte_and_resyncs) {
  Bytes bad = make(1, 1, 0x0308C2, kPayload4);
  bad[4] ^= 0x40;  // bez EE BB w reszcie, więc reszta ramki to śmieci
  Bytes good = make(2, 2, 0x05041A, {7, 7});
  for (size_t chunk : {size_t(0), size_t(1), size_t(5)}) {
    Run r(cat({bad, good}), chunk);
    const Stats& s = r.p.stats();
    CHECK_EQ(s.frames_ok, 1);
    CHECK_EQ(s.err_header_crc, 1);
    CHECK_EQ(s.err_payload_crc, 0);
    CHECK_EQ(s.err_kind, 0);
    CHECK_EQ(s.err_junk, 1);
    CHECK_EQ(s.crc_failures(), 1);
    CHECK_EQ(s.bytes_junk, bad.size() - 1);
    CHECK_EQ(s.discarded, bad.size());  // 1 bajt błędu + reszta jako śmieci
    CHECK_EQ(r.sink.v.size(), 3);
    if (r.sink.v.size() == 3) {
      CHECK(r.sink.v[0].status == Status::HeaderCrc);
      CHECK_EQ(r.sink.v[0].raw.size(), 8);
      CHECK(r.sink.v[1].status == Status::Junk);
      CHECK(r.sink.v[2].status == Status::Ok);
    }
  }
}

TEST(bad_kind_is_not_a_crc_failure) {
  Bytes b = make(1, 1, 0x0308C2, kPayload4);
  b[2] = 0x13;
  b[7] = crc8_header(b.data() + 2, 5);
  Run r(cat({b, make(2, 4, 1, {})}));
  const Stats& s = r.p.stats();
  CHECK_EQ(s.err_kind, 1);
  CHECK_EQ(s.crc_failures(), 0);
  CHECK_EQ(s.err_header_crc, 0);
  CHECK_EQ(s.frames_ok, 1);
  CHECK_EQ(s.discarded, b.size());
  CHECK(r.sink.v[0].status == Status::Kind);
}

TEST(payload_crc_error_discards_one_byte) {
  Bytes bad = make(1, 2, 0x0308C2, {1, 2, 3, 4, 5, 6});
  bad[bad.size() - 2] ^= 0x01;
  Run r(cat({bad, make(3, 1, 0x0308C2, kPayload4)}), 3);
  const Stats& s = r.p.stats();
  CHECK_EQ(s.err_payload_crc, 1);
  CHECK_EQ(s.crc_failures(), 1);
  CHECK_EQ(s.frames_ok, 1);
  CHECK_EQ(s.discarded, bad.size());
  CHECK(r.sink.v[0].status == Status::PayloadCrc);
  CHECK_EQ(r.sink.v[0].raw.size(), bad.size());
}

TEST(sync_inside_payload_is_a_valid_frame) {
  Bytes f = make(5, 1, 0x0308C2, {0xEE, 0xBB, 0x11, 0xEE, 0xBB});
  Run r(cat({f, f}), 1);
  CHECK_EQ(r.p.stats().frames_ok, 2);
  CHECK_EQ(r.p.stats().discarded, 0);
  CHECK_EQ(r.sink.v.size(), 2);
}

TEST(frame_hidden_in_corrupted_one_is_recovered) {
  // Zewnętrzna ramka z dobrym nagłówkiem i złym CRC payloadu, w której payloadzie leży dobra ramka.
  Bytes inner = make(2, 2, 0x05041A, {9, 8, 7});
  Bytes payload = cat({Bytes{1, 2, 3}, inner, Bytes{4, 5}});
  Bytes outer = make(1, 1, 0x0B0001, payload);
  outer[outer.size() - 1] ^= 0xFF;
  for (size_t chunk : {size_t(0), size_t(1), size_t(7)}) {
    Run r(outer, chunk);
    CHECK_EQ(r.p.stats().err_payload_crc, 1);
    CHECK_EQ(r.p.stats().frames_ok, 1);
    CHECK_EQ(r.p.stats().crc_failures(), 1);
    // odrzucone: EE (1) + reszta nagłówka zewnętrznej (7) + 3 B przed ramką wewnętrzną
    // + 2 B po niej + CRC-16 zewnętrznej (2)
    CHECK_EQ(r.p.stats().discarded, 1 + 7 + 3 + 2 + 2);
    CHECK_EQ(r.p.pending(), 0);
    bool found = false;
    for (const Ev& e : r.sink.v) found |= e.status == Status::Ok && e.addr == 0x05041A && e.payload == Bytes({9, 8, 7});
    CHECK(found);
  }
  // ten sam efekt dla uszkodzonego CRC nagłówka (ramka wewnętrzna zaczyna się w "payloadzie")
  Bytes outer2 = make(1, 1, 0x0B0001, payload);
  outer2[3] ^= 0x01;
  Run r2(cat({outer2, make(4, 4, 7, {})}), 2);
  CHECK_EQ(r2.p.stats().err_header_crc, 1);
  CHECK_EQ(r2.p.stats().frames_ok, 2);
}

TEST(trailing_ee_is_kept_and_completes_across_feeds) {
  Bytes f = make(1, 4, 0x0308C2, {});
  Bytes lead = {0x00, 0x11, 0xEE};
  Sink sink;
  Parser p(on_event, &sink);
  p.feed(lead.data(), lead.size());
  p.flush();
  CHECK_EQ(p.pending(), 1);
  CHECK_EQ(p.pending_data()[0], 0xEE);
  CHECK_EQ(p.stats().discarded, 2);  // końcowe EE nie jest odrzucone
  CHECK_EQ(p.stats().bytes_junk, 2);
  p.feed(f.data() + 1, f.size() - 1);  // zaczyna się od BB: EE z poprzedniego feed + BB = sync
  CHECK_EQ(p.stats().frames_ok, 1);
  CHECK_EQ(p.stats().discarded, 2);
  CHECK_EQ(p.pending(), 0);
  // EE nie należy do sync: staje się śmieciem
  const uint8_t tail[] = {0xEE, 0xEE};
  p.feed(tail, 2);
  CHECK_EQ(p.pending(), 1);
  CHECK_EQ(p.stats().discarded, 3);
  const uint8_t x = 0x42;
  p.feed(&x, 1);
  CHECK_EQ(p.pending(), 0);
  CHECK_EQ(p.stats().discarded, 5);
}

TEST(incomplete_frame_waits_and_is_reported_as_pending) {
  Bytes f = make(1, 1, 0x0308C2, {1, 2, 3, 4, 5, 6, 7, 8});
  for (size_t cut = 1; cut < f.size(); ++cut) {
    Sink sink;
    Parser p(on_event, &sink);
    p.feed(f.data(), cut);
    p.flush();
    CHECK_EQ(p.pending(), cut);
    CHECK(sink.v.empty());
    CHECK_EQ(p.stats().discarded, 0);
    CHECK(std::memcmp(p.pending_data(), f.data(), cut) == 0);
    p.feed(f.data() + cut, f.size() - cut);
    CHECK_EQ(p.stats().frames_ok, 1);
    CHECK_EQ(p.pending(), 0);
  }
}

TEST(junk_series_are_chunked_without_loss) {
  Bytes junk(kJunkChunk * 2 + 5, 0x11);
  Bytes s = cat({junk, make(1, 4, 1, {}), Bytes(3, 0x22)});
  for (size_t chunk : {size_t(0), size_t(1), size_t(10)}) {
    Run r(s, chunk);
    CHECK_EQ(r.p.stats().err_junk, 2);
    CHECK_EQ(r.p.stats().bytes_junk, junk.size() + 3);
    CHECK_EQ(r.p.stats().discarded, junk.size() + 3);
    CHECK_EQ(r.sink.v.size(), 5);  // 3 kawałki + ramka + 1 kawałek
    if (r.sink.v.size() == 5) {
      CHECK_EQ(r.sink.v[0].total_len, kJunkChunk);
      CHECK(!r.sink.v[0].junk_cont && r.sink.v[0].junk_more);
      CHECK(r.sink.v[1].junk_cont && r.sink.v[1].junk_more);
      CHECK(r.sink.v[2].junk_cont && !r.sink.v[2].junk_more);
      CHECK_EQ(r.sink.v[2].total_len, 5);
      CHECK(r.sink.v[3].status == Status::Ok);
      CHECK(r.sink.v[4].status == Status::Junk && !r.sink.v[4].junk_cont);
    }
  }
}

TEST(resync_with_false_sync_and_short_header) {
  // EE BB + 3 bajty i zaraz prawdziwa ramka: fałszywy nagłówek ma zły CRC, ramka się odzyskuje.
  Bytes s = cat({Bytes{0xEE, 0xBB, 0x01, 0x02, 0x03}, make(1, 1, 5, kPayload4)});
  Run r(s, 1);
  CHECK_EQ(r.p.stats().frames_ok, 1);
  CHECK_EQ(r.p.stats().err_header_crc, 1);
  CHECK_EQ(r.p.stats().discarded, 5);  // EE + (BB 01 02 03)
}

TEST(reset_clears_buffer_but_keeps_stats) {
  Bytes f = make(1, 1, 5, kPayload4);
  Sink sink;
  Parser p(on_event, &sink);
  p.feed(f.data(), 6);
  CHECK_EQ(p.pending(), 6);
  p.reset();
  CHECK_EQ(p.pending(), 0);
  CHECK_EQ(p.stats().bytes_in, 6);
  p.feed(f.data(), f.size());
  CHECK_EQ(p.stats().frames_ok, 1);
  p.clear_stats();
  CHECK_EQ(p.stats().bytes_in, 0);
}

TEST(max_size_frame_through_parser) {
  Bytes payload(256);
  for (size_t i = 0; i < 256; ++i) payload[i] = static_cast<uint8_t>(i * 7);
  Bytes f = make(9, 2, 0x123456, payload);
  CHECK_EQ(f.size(), 266);
  Run r(cat({f, f}), 100);
  CHECK_EQ(r.p.stats().frames_ok, 2);
  CHECK_EQ(r.sink.v.size(), 2);
  CHECK(r.sink.v[0].payload == payload);
  // uszkodzona największa ramka nie przepełnia bufora
  Bytes bad = f;
  bad[100] ^= 1;
  Run r2(cat({bad, f}), 13);
  CHECK_EQ(r2.p.stats().err_payload_crc, 1);
  CHECK_EQ(r2.p.stats().frames_ok, 1);
}

int main() { return minitest::run_all(); }

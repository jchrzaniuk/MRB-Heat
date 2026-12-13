// atmosframe_dump: dekoduje przechwycenie strumienia ATMOSNET i wypisuje JSON o tych
// samych kluczach co tools/atmosframe_oracle.py (py-atmos-serial).
//
//   atmosframe_dump stream FILE [--chunk N] [--check EXPECTED.json]
//   atmosframe_dump summary FILE [--chunk N] [--check EXPECTED.json]
//   atmosframe_dump events FILE [--chunk N]
//   atmosframe_dump telemetry FILE [--chunk N] [--check EXPECTED.json]
//   atmosframe_dump telemetry-summary FILE [--chunk N] [--check EXPECTED.json]
//
// stream:  lista ramek [sekwencja, rodzaj, adres, payload hex] + discarded_bytes,
//          crc_failures, truncated_tail (hex bajtów czekających w buforze po końcu danych).
// summary: to samo w skrócie (liczby, rozkład per rodzaj i adres, sha256 kanonicznej listy
//          ramek) dla dużych zrzutów, których nie trzymamy w repo.
// events:  jedna linia na zdarzenie parsera ("status długość"), do diagnostyki.
// telemetry: poprawne ramki idą do dekodera telemetrii; wynik to lista [numer ramki, [obserwacje]]
//          (tylko ramki z obserwacjami), obserwacja = "klucz|kanał|wartość|adres_źródła":
//          liczby jako %.2f, flagi true/false, zegar "rtc|0|pola|adres". Numer = indeks poprawnej
//          ramki w strumieniu od 0. telemetry-summary: bez listy, z liczbami i sha256.
// --chunk N podaje wejście parserowi kawałkami po N bajtów (0 = całość).
// --check porównuje wspólne klucze z plikiem expected (kolejność kluczy bez znaczenia).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "atmosframe/frame.h"
#include "atmosframe/telemetry.h"
#include "emit.h"
#include "json.h"
#include "sha256.h"

namespace {

using atmosframe::Event;
using atmosframe::Status;

bool read_file(const std::string& path, std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

struct Collector {
  std::vector<std::string> frames;  // tablice JSON
  std::map<unsigned, size_t> by_kind;
  std::map<std::string, size_t> by_address;
  afsha::Sha256 sha;
  size_t count = 0;
  bool want_events = false;
  std::string events;
  // telemetria
  atmosframe::Decoder* decoder = nullptr;
  size_t frame_index = 0;
  std::vector<std::string> cur;  // obserwacje bieżącej ramki
  std::string tel_frames;        // JSON listy ramek
  size_t tel_frame_count = 0, tel_obs = 0;
  std::map<std::string, size_t> tel_by_key;
  afsha::Sha256 tel_sha;
};

std::string addr_hex(uint32_t a);

void tel_add(Collector* c, const std::string& key, const std::string& line) {
  c->cur.push_back(line);
  ++c->tel_by_key[key];
}

void on_observation(void* ctx, const atmosframe::Observation& o) {
  auto* c = static_cast<Collector*>(ctx);
  char val[600];
  if (atmosframe::key_is_flag(o.key)) std::snprintf(val, sizeof val, "%s", o.flag ? "true" : "false");
  else std::snprintf(val, sizeof val, "%.2f", o.value);
  const std::string name = atmosframe::key_name(o.key);
  tel_add(c, name, name + "|" + std::to_string(o.channel) + "|" + val + "|" + addr_hex(o.source_address));
}

void on_rtc(void* ctx, const atmosframe::Rtc& r) {
  auto* c = static_cast<Collector*>(ctx);
  char b[160];
  std::snprintf(b, sizeof b, "rtc|0|flags=%u,hour=%u,minute=%u,second=%u,day=%u,month=%u,year=%u,weekday=%u|%s",
                r.flags, r.hour, r.minute, r.second, r.day, r.month, r.year, r.weekday,
                addr_hex(r.source_address).c_str());
  tel_add(c, "rtc", b);
}

std::string addr_hex(uint32_t a) {
  char b[8];
  std::snprintf(b, sizeof b, "%06x", static_cast<unsigned>(a));
  return b;
}

void on_event(void* ctx, const Event& ev) {
  auto* c = static_cast<Collector*>(ctx);
  if (c->want_events) {
    c->events += std::string(atmosframe::status_name(ev.status)) + " " + std::to_string(ev.total_len) +
                 (ev.status == Status::Junk && ev.junk_cont ? " cont" : "") + "\n";
  }
  if (ev.status != Status::Ok) return;
  const atmosframe::Frame& f = ev.frame;
  if (c->decoder != nullptr) {
    c->cur.clear();
    c->decoder->feed(f);
    if (!c->cur.empty()) {
      std::string row = (c->tel_frame_count ? ",\n[" : "[") + std::to_string(c->frame_index) + ",[";
      for (size_t i = 0; i < c->cur.size(); ++i) {
        row += (i ? "," : "") + afemit::quote(c->cur[i]);
        c->tel_sha.update(std::to_string(c->frame_index) + " " + c->cur[i] + "\n");
      }
      c->tel_frames += row + "]]";
      ++c->tel_frame_count;
      c->tel_obs += c->cur.size();
    }
    ++c->frame_index;
    return;
  }
  const std::string ph = afemit::hex(f.payload, f.payload_len);
  c->frames.push_back("[" + std::to_string(f.sequence) + "," + std::to_string(f.kind) + "," +
                      std::to_string(f.address) + "," + afemit::quote(ph) + "]");
  ++c->count;
  ++c->by_kind[f.kind];
  ++c->by_address[addr_hex(f.address)];
  char head[32];
  std::snprintf(head, sizeof head, "%x %x %06x ", f.sequence, f.kind, static_cast<unsigned>(f.address));
  c->sha.update(std::string(head) + ph + "\n");  // kanoniczna linia (jak w wyroczni)
}

void feed_chunks(atmosframe::Parser& p, const std::vector<uint8_t>& data, size_t chunk) {
  if (chunk == 0) chunk = data.size() ? data.size() : 1;
  for (size_t off = 0; off < data.size(); off += chunk) {
    size_t n = data.size() - off < chunk ? data.size() - off : chunk;
    p.feed(data.data() + off, n);
  }
  p.flush();
}

int usage() {
  std::fputs(
      "użycie:\n  atmosframe_dump stream FILE [--chunk N] [--check EXPECTED.json]\n"
      "  atmosframe_dump summary FILE [--chunk N] [--check EXPECTED.json]\n"
      "  atmosframe_dump events FILE [--chunk N]\n"
      "  atmosframe_dump telemetry|telemetry-summary FILE [--chunk N] [--check EXPECTED.json]\n",
      stderr);
  return 2;
}

bool parse_json_file(const std::string& path, afjson::Value* out) {
  std::vector<uint8_t> data;
  if (!read_file(path, &data)) {
    std::fprintf(stderr, "nie można czytać %s\n", path.c_str());
    return false;
  }
  afjson::Parser p(reinterpret_cast<const char*>(data.data()), data.size());
  if (!p.parse(out)) {
    std::fprintf(stderr, "%s: błąd JSON: %s\n", path.c_str(), p.error().c_str());
    return false;
  }
  return true;
}

// Porównuje klucze obecne w wyniku C++ z tymi samymi kluczami w expected (expected ma
// dodatkowe klucze meta: format, wersja wyroczni). Brak klucza z C++ w expected = różnica.
int check_against(const std::string& actual_json, const std::string& expected_path) {
  afjson::Value expected, actual;
  if (!parse_json_file(expected_path, &expected)) return 2;
  afjson::Parser p(actual_json.data(), actual_json.size());
  if (!p.parse(&actual)) {
    std::fprintf(stderr, "wewnętrzny błąd: własny JSON nie parsuje się: %s\n", p.error().c_str());
    return 2;
  }
  afjson::Value exp_trimmed;
  exp_trimmed.type = afjson::Value::Obj;
  for (const auto& kv : actual.obj) {
    const afjson::Value* e = expected.get(kv.first);
    if (!e) {
      std::fprintf(stderr, "RÓŻNICA względem %s: brak klucza \"%s\" w expected\n", expected_path.c_str(),
                   kv.first.c_str());
      return 1;
    }
    exp_trimmed.obj.emplace_back(kv.first, *e);
  }
  std::string where;
  if (!afjson::equal(exp_trimmed, actual, "$", &where)) {
    std::fprintf(stderr, "RÓŻNICA względem %s: %s\n", expected_path.c_str(), where.c_str());
    return 1;
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return usage();
  const std::string cmd = argv[1];
  const bool tel = cmd == "telemetry" || cmd == "telemetry-summary";
  if (cmd != "stream" && cmd != "summary" && cmd != "events" && !tel) return usage();
  std::string file, check;
  size_t chunk = 0;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--chunk") && i + 1 < argc) chunk = std::strtoul(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--check") && i + 1 < argc) check = argv[++i];
    else if (file.empty()) file = argv[i];
    else return usage();
  }
  if (file.empty()) return usage();
  std::vector<uint8_t> data;
  if (!read_file(file, &data)) {
    std::fprintf(stderr, "nie można czytać %s\n", file.c_str());
    return 2;
  }
  Collector col;
  col.want_events = cmd == "events";
  atmosframe::Decoder decoder(on_observation, on_rtc, &col);
  if (tel) col.decoder = &decoder;
  atmosframe::Parser parser(on_event, &col);
  feed_chunks(parser, data, chunk);
  if (col.want_events) {
    std::fputs(col.events.c_str(), stdout);
    return 0;
  }
  if (tel) {
    std::string out = "{\"frames\":" + std::to_string(col.frame_index) + ",\"observations\":" +
                      std::to_string(col.tel_obs) + ",\"frames_with_observations\":" +
                      std::to_string(col.tel_frame_count) + ",\"by_key\":{";
    bool first = true;
    for (const auto& kv : col.tel_by_key) {
      out += std::string(first ? "" : ",") + "\"" + kv.first + "\":" + std::to_string(kv.second);
      first = false;
    }
    out += "},\"events_sha256\":\"" + col.tel_sha.hex() + "\"";
    if (cmd == "telemetry") out += ",\"events\":[\n" + col.tel_frames + "]";
    out += "}\n";
    if (!check.empty()) return check_against(out, check);
    std::fputs(out.c_str(), stdout);
    return 0;
  }
  const atmosframe::Stats& s = parser.stats();
  std::string out = "{\"crc_failures\":" + std::to_string(s.crc_failures()) +
                    ",\"discarded_bytes\":" + std::to_string(s.discarded) +
                    ",\"truncated_tail\":" + afemit::quote(afemit::hex(parser.pending_data(), parser.pending()));
  if (cmd == "stream") {
    out += ",\"frames\":[\n";
    for (size_t i = 0; i < col.frames.size(); ++i) out += (i ? ",\n" : "") + col.frames[i];
    out += "]}\n";
  } else {
    out += ",\"frames\":" + std::to_string(col.count) + ",\"by_kind\":{";
    bool first = true;
    for (const auto& kv : col.by_kind) {
      out += std::string(first ? "" : ",") + "\"" + std::to_string(kv.first) + "\":" + std::to_string(kv.second);
      first = false;
    }
    out += "},\"by_address\":{";
    first = true;
    for (const auto& kv : col.by_address) {
      out += std::string(first ? "" : ",") + "\"" + kv.first + "\":" + std::to_string(kv.second);
      first = false;
    }
    out += "},\"frames_sha256\":\"" + col.sha.hex() + "\"}\n";
  }
  if (!check.empty()) return check_against(out, check);
  std::fputs(out.c_str(), stdout);
  return 0;
}

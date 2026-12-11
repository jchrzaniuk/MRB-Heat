// plumframe_dump: dekoduje przechwycenie strumienia RS-485 i wypisuje JSON o tych
// samych kluczach co tools/plumframe_oracle.py (PyPlumIO), albo zrzut tekstowy.
//
//   plumframe_dump stream FILE [--text] [--chunk N] [--check EXPECTED.json]
//   plumframe_dump cases  CASES.json [--check]
//   plumframe_dump totext FILE [--chunk N] [--limit BYTES]
//
// stream: FILE to surowe bajty (albo zrzut tekstowy z --text, wtedy liczą się
//         tylko linie "ok"); --chunk N podaje wejście parserowi kawałkami po N bajtów.
// cases:  plik expected z wyroczni; dekoduje pole "payload" każdego przypadku
//         i drukuje wynik; z --check porównuje z zawartością pliku.
// totext: strumień -> zrzut tekstowy "t_ms status hex" (t_ms = 0, brak zegara w pliku);
//         --limit BYTES obcina wyjście (z linią #TRUNCATED na końcu, całość <= BYTES).
// stream: seria śmieci (kilka zdarzeń Junk z junk_cont) liczy się jako jedno zdarzenie "junk"
//         o długości całej serii (jak w wyroczni); schemat z ramek 213 jest podawany
//         dekoderowi ramek 8 tak jak robi to EcoMAX w PyPlumIO.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "emit.h"
#include "json.h"
#include "plumframe/dump.h"
#include "plumframe/frame.h"
#include "plumframe/frame_types.h"
#include "plumframe/program_version.h"
#include "plumframe/regulator_data.h"
#include "plumframe/regulator_data_schema.h"
#include "plumframe/sensor_data.h"

namespace {

using plumframe::Event;
using plumframe::Status;

bool read_file(const std::string& path, std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

struct StreamCollector {
  std::vector<std::pair<std::string, size_t>> events;  // (status, długość; Junk: cała seria)
  plumframe::RegulatorDataSchema schema;  // ostatni poprawny, niepusty schemat z ramki 213
  std::string schema_hex;                 // jego surowy payload (pusty = brak schematu)
  std::vector<std::string> frames;  // obiekty JSON
  std::vector<std::string> decoded;
  std::map<std::string, size_t> decoded_index;  // typ+payload -> indeks
  std::vector<std::string> text;
  bool want_text = false;
};

void on_event(void* ctx, const Event& ev) {
  auto* c = static_cast<StreamCollector*>(ctx);
  if (ev.status == Status::Junk && ev.junk_cont && !c->events.empty())
    c->events.back().second += ev.total_len;
  else
    c->events.emplace_back(plumframe::status_name(ev.status), ev.total_len);
  if (c->want_text) {
    char line[plumframe::kDumpMaxLine];
    if (plumframe::dump_format_event(line, sizeof line, ev) > 0) c->text.emplace_back(line);
  }
  if (ev.status != Status::Ok) return;
  const plumframe::Frame& f = ev.frame;
  pfemit::List o;
  o.raw("type", std::to_string(f.frame_type));
  const char* name = plumframe::frame_type_name(f.frame_type);
  o.raw("name", name ? pfemit::quote(name) : "null");
  o.raw("recipient", std::to_string(f.recipient));
  o.raw("sender", std::to_string(f.sender));
  o.raw("sender_type", std::to_string(f.sender_type));
  o.raw("econet_version", std::to_string(f.econet_version));
  o.raw("payload_len", std::to_string(f.payload_len));
  std::string dec = "null";
  const bool is_reg = f.frame_type == plumframe::kFrameTypeRegulatorData;
  const bool is_schema = f.frame_type == plumframe::kFrameTypeRegulatorDataSchemaResponse;
  if (f.frame_type == plumframe::kFrameTypeSensorData ||
      f.frame_type == plumframe::kFrameTypeProgramVersionResponse || is_reg || is_schema) {
    std::string key = std::to_string(f.frame_type) + ":" + pfemit::hex(f.payload, f.payload_len);
    if (is_reg) key += ":" + c->schema_hex;
    auto it = c->decoded_index.find(key);
    if (it == c->decoded_index.end()) {
      pfemit::List d;
      d.raw("type", std::to_string(f.frame_type));
      std::string members;
      if (f.frame_type == plumframe::kFrameTypeSensorData)
        members = pfemit::sensor_result_members(f.payload, f.payload_len);
      else if (is_reg)
        members = pfemit::regdata_result_members(f.payload, f.payload_len,
                                                 c->schema_hex.empty() ? nullptr : &c->schema) +
                  ",\"schema\":" + pfemit::quote(c->schema_hex);
      else if (is_schema)
        members = pfemit::schema_result_members(f.payload, f.payload_len);
      else
        members = pfemit::version_result_members(f.payload, f.payload_len);
      std::string full = d.str();
      full.pop_back();
      full += "," + members + "}";
      c->decoded.push_back(full);
      it = c->decoded_index.emplace(key, c->decoded.size() - 1).first;
    }
    dec = std::to_string(it->second);
    if (is_schema) {  // jak EcoMAX: schemat zastępuje poprzedni tylko gdy poprawny i niepusty
      if (plumframe::update_regulator_data_schema(&c->schema, f.payload, f.payload_len) ==
              plumframe::SchemaStatus::Ok &&
          f.payload_len >= 2 && (f.payload[0] | f.payload[1]) != 0)
        c->schema_hex = pfemit::hex(f.payload, f.payload_len);
    }
  }
  o.raw("decoded", dec);
  c->frames.push_back(o.str());
}

std::string events_json(const std::vector<std::pair<std::string, size_t>>& v) {
  std::string s;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) s += ",";
    s += "[" + pfemit::quote(v[i].first) + "," + std::to_string(v[i].second) + "]";
  }
  return s;
}

std::string join(const std::vector<std::string>& v, const char* sep) {
  std::string s;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) s += sep;
    s += v[i];
  }
  return s;
}

void feed_chunks(plumframe::Parser& p, const std::vector<uint8_t>& data, size_t chunk) {
  if (chunk == 0) chunk = data.size() ? data.size() : 1;
  for (size_t off = 0; off < data.size(); off += chunk) {
    size_t n = data.size() - off < chunk ? data.size() - off : chunk;
    p.feed(data.data() + off, n);
  }
  p.flush();
}

int usage() {
  std::fputs(
      "użycie:\n  plumframe_dump stream FILE [--text] [--chunk N] [--check EXPECTED.json]\n"
      "  plumframe_dump cases CASES.json [--check]\n  plumframe_dump totext FILE [--chunk N] [--limit BYTES]\n",
      stderr);
  return 2;
}

bool parse_json_file(const std::string& path, pfjson::Value* v) {
  std::vector<uint8_t> bytes;
  if (!read_file(path, &bytes)) {
    std::fprintf(stderr, "nie można czytać %s\n", path.c_str());
    return false;
  }
  pfjson::Parser p(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  if (!p.parse(v)) {
    std::fprintf(stderr, "%s: błąd JSON: %s\n", path.c_str(), p.error().c_str());
    return false;
  }
  return true;
}

int check_against(const std::string& actual_json, const std::string& expected_path,
                  const char* top_key) {
  pfjson::Value expected, actual;
  if (!parse_json_file(expected_path, &expected)) return 2;
  pfjson::Parser p(actual_json.data(), actual_json.size());
  if (!p.parse(&actual)) {
    std::fprintf(stderr, "wewnętrzny błąd: własny JSON nie parsuje się: %s\n", p.error().c_str());
    return 2;
  }
  const pfjson::Value* exp = &expected;
  if (top_key != nullptr) {
    exp = expected.get(top_key);
    if (!exp) {
      std::fprintf(stderr, "%s: brak klucza %s\n", expected_path.c_str(), top_key);
      return 2;
    }
  }
  // Dla stream expected ma dodatkowe klucze meta (format, pyplumio) — porównujemy wspólne.
  const pfjson::Value* act = top_key ? actual.get(top_key) : &actual;
  if (!act) { std::fputs("brak klucza w wyniku C++\n", stderr); return 2; }
  std::string where;
  if (top_key == nullptr) {
    pfjson::Value trimmed;
    trimmed.type = pfjson::Value::Obj;
    for (const auto& kv : actual.obj) trimmed.obj.push_back(kv);
    pfjson::Value exp_trimmed;
    exp_trimmed.type = pfjson::Value::Obj;
    for (const auto& kv : exp->obj)
      if (actual.get(kv.first)) exp_trimmed.obj.push_back(kv);
    if (!pfjson::equal(exp_trimmed, trimmed, "$", &where)) {
      std::fprintf(stderr, "RÓŻNICA względem %s: %s\n", expected_path.c_str(), where.c_str());
      return 1;
    }
    return 0;
  }
  if (!pfjson::equal(*exp, *act, "$", &where)) {
    std::fprintf(stderr, "RÓŻNICA względem %s: %s\n", expected_path.c_str(), where.c_str());
    return 1;
  }
  return 0;
}

int cmd_stream(int argc, char** argv) {
  std::string file, check;
  bool text_in = false;
  size_t chunk = 0;
  for (int i = 0; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--text")) text_in = true;
    else if (!std::strcmp(argv[i], "--chunk") && i + 1 < argc) chunk = std::strtoul(argv[++i], nullptr, 10);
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
  StreamCollector col;
  plumframe::Parser parser(on_event, &col);
  if (text_in) {
    std::string all(data.begin(), data.end());
    std::istringstream in(all);
    std::string line;
    std::vector<uint8_t> buf(plumframe::kMaxFrameSize);
    size_t skipped = 0, bad = 0;
    while (std::getline(in, line)) {
      plumframe::DumpRecord rec;
      plumframe::DumpParse r = plumframe::dump_parse_line(line.data(), line.size(), &rec, buf.data(), buf.size());
      if (r == plumframe::DumpParse::Error) ++bad;
      if (r == plumframe::DumpParse::Truncated) {
        std::fputs("zrzut obcięty limitem rozmiaru (#TRUNCATED): dalszych zdarzeń brak\n", stderr);
        break;
      }
      if (r != plumframe::DumpParse::Record) continue;
      if (rec.status != Status::Ok) { ++skipped; continue; }
      parser.feed(buf.data(), rec.raw_len, rec.t_ms);
    }
    parser.flush();
    if (bad || skipped)
      std::fprintf(stderr, "zrzut: %zu linii błędnych, %zu linii z błędem ramki pominięto\n", bad, skipped);
  } else {
    feed_chunks(parser, data, chunk);
  }
  const plumframe::Stats& s = parser.stats();
  pfemit::List stats;
  stats.raw("frames_ok", std::to_string(s.frames_ok));
  stats.raw("errors", std::to_string(s.errors()));
  stats.raw("crc", std::to_string(s.err_crc));
  stats.raw("end", std::to_string(s.err_end));
  stats.raw("len", std::to_string(s.err_len));
  stats.raw("junk", std::to_string(s.err_junk));
  stats.raw("junk_bytes", std::to_string(s.bytes_junk));
  std::string out = "{\"stats\":" + stats.str() + ",\n\"events\":[" + events_json(col.events) +
                    "],\n\"frames\":[" + join(col.frames, ",\n") + "],\n\"decoded\":[" +
                    join(col.decoded, ",\n") + "]}\n";
  if (!check.empty()) return check_against(out, check, nullptr);
  std::fputs(out.c_str(), stdout);
  return 0;
}

bool unhex(const std::string& s, std::vector<uint8_t>* out) {
  if (s.size() % 2) return false;
  out->clear();
  auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  for (size_t i = 0; i < s.size(); i += 2) {
    int h = v(s[i]), l = v(s[i + 1]);
    if (h < 0 || l < 0) return false;
    out->push_back(static_cast<uint8_t>(h * 16 + l));
  }
  return true;
}

int cmd_cases(int argc, char** argv) {
  std::string file;
  bool check = false;
  for (int i = 0; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--check")) check = true;
    else if (file.empty()) file = argv[i];
    else return usage();
  }
  if (file.empty()) return usage();
  pfjson::Value root;
  if (!parse_json_file(file, &root)) return 2;
  const pfjson::Value* cases = root.get("cases");
  if (!cases || cases->type != pfjson::Value::Arr) {
    std::fprintf(stderr, "%s: brak tablicy \"cases\"\n", file.c_str());
    return 2;
  }
  std::vector<std::string> out;
  for (const auto& c : cases->arr) {
    const pfjson::Value* id = c.get("id");
    const pfjson::Value* kind = c.get("kind");
    const pfjson::Value* payload = c.get("payload");
    std::vector<uint8_t> bytes;
    if (!id || !kind || !payload || !unhex(payload->str, &bytes)) {
      std::fprintf(stderr, "%s: zły przypadek\n", file.c_str());
      return 2;
    }
    pfemit::List o;
    o.raw("id", pfemit::quote(id->str));
    o.raw("kind", pfemit::quote(kind->str));
    o.raw("payload", pfemit::quote(payload->str));
    std::string members;
    const pfjson::Value* schema_hex = c.get("schema");
    plumframe::RegulatorDataSchema schema;
    bool have_schema = false;
    if (schema_hex) {
      std::vector<uint8_t> sb;
      if (!unhex(schema_hex->str, &sb)) { std::fprintf(stderr, "%s: zły schemat\n", file.c_str()); return 2; }
      plumframe::update_regulator_data_schema(&schema, sb.data(), sb.size());
      have_schema = !schema.empty();
      o.raw("schema", pfemit::quote(schema_hex->str));
    }
    if (kind->str == "regdata_schema") members = pfemit::schema_result_members(bytes.data(), bytes.size());
    else if (kind->str == "regdata")
      members = pfemit::regdata_result_members(bytes.data(), bytes.size(), have_schema ? &schema : nullptr);
    else if (kind->str == "sensor") members = pfemit::sensor_result_members(bytes.data(), bytes.size());
    else if (kind->str == "version") members = pfemit::version_result_members(bytes.data(), bytes.size());
    else {
      std::fprintf(stderr, "nieznany rodzaj przypadku: %s\n", kind->str.c_str());
      return 2;
    }
    std::string full = o.str();
    full.pop_back();
    out.push_back(full + "," + members + "}");
  }
  std::string doc = "{\"cases\":[" + join(out, ",\n") + "]}\n";
  if (check) {
    int rc = check_against(doc, file, "cases");
    if (rc == 0) std::fprintf(stderr, "cases: %zu przypadków zgodnych\n", out.size());
    return rc;
  }
  std::fputs(doc.c_str(), stdout);
  return 0;
}

int cmd_totext(int argc, char** argv) {
  std::string file;
  size_t chunk = 0, limit = 0;
  for (int i = 0; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--chunk") && i + 1 < argc) chunk = std::strtoul(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--limit") && i + 1 < argc) limit = std::strtoul(argv[++i], nullptr, 10);
    else if (file.empty()) file = argv[i];
    else return usage();
  }
  if (file.empty()) return usage();
  std::vector<uint8_t> data;
  if (!read_file(file, &data)) return 2;
  StreamCollector col;
  col.want_text = true;
  plumframe::Parser parser(on_event, &col);
  feed_chunks(parser, data, chunk);
  plumframe::DumpBudget budget(limit);
  for (const auto& l : col.text) {
    if (!budget.admit(l.size())) break;
    std::puts(l.c_str());
  }
  if (budget.truncated()) std::puts(plumframe::kDumpTruncatedMarker);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return usage();
  const std::string cmd = argv[1];
  if (cmd == "stream") return cmd_stream(argc - 2, argv + 2);
  if (cmd == "cases") return cmd_cases(argc - 2, argv + 2);
  if (cmd == "totext") return cmd_totext(argc - 2, argv + 2);
  return usage();
}

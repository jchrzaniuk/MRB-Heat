// Patrz plum_core.h. Licencja: MIT (c) Jakub Chrzaniuk.
#include "plum_core.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace plum_listener {

namespace {

constexpr size_t kRecHeader = 8;  // t_ms (4, LE), raw_len (2, LE), status (1), 0 (1)
constexpr uint8_t kRecTx = 0xFF;  // znacznik rekordu: ramka nadana przez wsad (linia #TX)
const char kDumpHeaderLine[] = "# plum_listener: starsze zdarzenia wyparte z bufora kolowego\n";

const char* const kStateNames[] = {"off",         "stabilization", "kindling", "working",
                                   "supervision", "paused",        "standby", "burning_off",
                                   "alert",       "manual",        "unsealing", "other"};

// Linia komentarza "#TX <t_ms> <hex>" (czytnik zrzutu pomija linie od '#').
size_t format_tx_line(char* out, size_t cap, uint32_t t_ms, const uint8_t* raw, size_t n) {
  static const char kHex[] = "0123456789abcdef";
  char num[10];
  size_t nd = 0;
  uint32_t v = t_ms;
  do {
    num[nd++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  const size_t need = 4 + nd + 1 + 2 * n + 1;  // "#TX " + liczba + ' ' + hex + '\0'
  if (need > cap) return 0;
  size_t o = 0;
  out[o++] = '#';
  out[o++] = 'T';
  out[o++] = 'X';
  out[o++] = ' ';
  while (nd > 0) out[o++] = num[--nd];
  out[o++] = ' ';
  for (size_t i = 0; i < n; ++i) {
    out[o++] = kHex[raw[i] >> 4];
    out[o++] = kHex[raw[i] & 0x0F];
  }
  out[o] = '\0';
  return o;
}

}  // namespace

const char* device_state_name(uint8_t state) {
  return state < sizeof(kStateNames) / sizeof(kStateNames[0]) ? kStateNames[state] : nullptr;
}

Core::Core() : parser_(&Core::on_event_, this) {}

// --- bufor kołowy ------------------------------------------------------------

void Core::set_dump_buffer(uint8_t* buf, size_t cap) {
  if (buf == nullptr || cap < kMinDumpBuffer) {
    ring_ = nullptr;
    ring_cap_ = 0;
  } else {
    ring_ = buf;
    ring_cap_ = cap;
  }
  ring_head_ = ring_tail_ = 0;
  dump_overwritten_ = 0;
}

void Core::dump_clear() { ring_tail_ = ring_head_; }

void Core::ring_read(uint64_t abs, uint8_t* out, size_t n) const {
  size_t pos = static_cast<size_t>(abs % ring_cap_);
  const size_t first = ring_cap_ - pos < n ? ring_cap_ - pos : n;
  std::memcpy(out, ring_ + pos, first);
  if (first < n) std::memcpy(out + first, ring_, n - first);
}

void Core::ring_write(uint64_t abs, const uint8_t* in, size_t n) {
  size_t pos = static_cast<size_t>(abs % ring_cap_);
  const size_t first = ring_cap_ - pos < n ? ring_cap_ - pos : n;
  std::memcpy(ring_ + pos, in, first);
  if (first < n) std::memcpy(ring_, in + first, n - first);
}

void Core::dump_put(uint32_t t_ms, uint8_t status, const uint8_t* raw, size_t n) {
  if (ring_ == nullptr) return;
  const size_t need = kRecHeader + n;
  if (need > ring_cap_ || n > 0xFFFF) return;
  while (ring_cap_ - dump_used() < need) {  // wypieranie najstarszych rekordów
    uint8_t h[kRecHeader];
    ring_read(ring_tail_, h, kRecHeader);
    const size_t len = static_cast<size_t>(h[4]) | (static_cast<size_t>(h[5]) << 8);
    ring_tail_ += kRecHeader + len;
    ++dump_overwritten_;
  }
  uint8_t h[kRecHeader] = {static_cast<uint8_t>(t_ms),       static_cast<uint8_t>(t_ms >> 8),
                           static_cast<uint8_t>(t_ms >> 16), static_cast<uint8_t>(t_ms >> 24),
                           static_cast<uint8_t>(n),          static_cast<uint8_t>(n >> 8),
                           status,                           0};
  ring_write(ring_head_, h, kRecHeader);
  if (n > 0) ring_write(ring_head_ + kRecHeader, raw, n);
  ring_head_ += need;
}

void Core::dump_store(const plumframe::Event& ev) {
  dump_put(ev.t_ms, static_cast<uint8_t>(ev.status), ev.raw, ev.raw_len);
}

void Core::dump_store_tx(uint32_t t_ms, const uint8_t* raw, size_t n) { dump_put(t_ms, kRecTx, raw, n); }

void Core::dump_begin(DumpCursor* c, size_t limit_bytes) const {
  *c = DumpCursor();
  c->pos = ring_tail_;
  c->budget = plumframe::DumpBudget(limit_bytes);
  c->phase = ring_ == nullptr ? 3 : 0;
}

size_t Core::dump_read(DumpCursor* c, char* out, size_t cap) {
  size_t w = 0;
  while (w < cap && c->phase != 3) {
    const char* src = nullptr;
    size_t len = 0;
    if (c->phase == 0) {
      if (ring_tail_ == 0 || dump_overwritten_ == 0) {
        c->phase = 1;
        continue;
      }
      src = kDumpHeaderLine;
      len = sizeof(kDumpHeaderLine) - 1;
    } else if (c->phase == 1) {
      if (c->pos < ring_tail_) {  // rekord, który czytaliśmy, został wyparty
        c->pos = ring_tail_;
        if (c->line_off > 0) {  // urwana linia: domknij, żeby nie skleiła się z następną
          c->line_off = 0;
          out[w++] = '\n';
          continue;
        }
      }
      if (c->pos >= ring_head_) {
        c->phase = 3;
        continue;
      }
      uint8_t h[kRecHeader];
      ring_read(c->pos, h, kRecHeader);
      const uint32_t t_ms = static_cast<uint32_t>(h[0]) | (static_cast<uint32_t>(h[1]) << 8) |
                            (static_cast<uint32_t>(h[2]) << 16) | (static_cast<uint32_t>(h[3]) << 24);
      const size_t n = static_cast<size_t>(h[4]) | (static_cast<size_t>(h[5]) << 8);
      ring_read(c->pos + kRecHeader, rec_scratch_, n);
      const size_t l = h[6] == kRecTx ? format_tx_line(line_scratch_, sizeof line_scratch_, t_ms, rec_scratch_, n)
                                      : plumframe::dump_format_line(line_scratch_, sizeof line_scratch_, t_ms,
                                                                    static_cast<plumframe::Status>(h[6]), rec_scratch_, n);
      if (l == 0) {  // nie powinno się zdarzyć; pomiń rekord
        c->pos += kRecHeader + n;
        c->line_off = 0;
        continue;
      }
      if (c->line_off == 0 && !c->budget.admit(l)) {
        c->phase = 2;
        continue;
      }
      line_scratch_[l] = '\n';
      src = line_scratch_;
      len = l + 1;
      // po oddaniu całej linii przesuwamy pos (patrz niżej)
      const size_t left = len - c->line_off;
      const size_t take = left < cap - w ? left : cap - w;
      std::memcpy(out + w, src + c->line_off, take);
      w += take;
      c->line_off += take;
      if (c->line_off == len) {
        c->pos += kRecHeader + n;
        c->line_off = 0;
      }
      continue;
    } else {  // phase 2: znacznik obcięcia
      static const char kMarker[] = "#TRUNCATED\n";
      src = kMarker;
      len = sizeof(kMarker) - 1;
      const size_t left = len - c->line_off;
      const size_t take = left < cap - w ? left : cap - w;
      std::memcpy(out + w, src + c->line_off, take);
      w += take;
      c->line_off += take;
      if (c->line_off == len) c->phase = 3;
      continue;
    }
    // phase 0: nagłówek
    const size_t left = len - c->line_off;
    const size_t take = left < cap - w ? left : cap - w;
    std::memcpy(out + w, src + c->line_off, take);
    w += take;
    c->line_off += take;
    if (c->line_off == len) {
      c->line_off = 0;
      c->phase = 1;
    }
  }
  return w;
}

void Core::dump_clear_through(const DumpCursor& c) {
  if (c.pos > ring_tail_) ring_tail_ = c.pos < ring_head_ ? c.pos : ring_head_;
}

// --- wejście -----------------------------------------------------------------

void Core::enable_polling(uint32_t now_ms, uint32_t listen_ms) { poll_.start(now_ms, listen_ms); }

size_t Core::take_tx(uint8_t* out, size_t cap, uint32_t now_ms) {
  if (!poll_.enabled() || cap < plumframe::kPollMaxTxFrame) return 0;
  const size_t n = poll_.take_tx(out, cap, now_ms);
  if (n > 0) dump_store_tx(now_ms, out, n);
  return n;
}

void Core::feed(const uint8_t* data, size_t len, uint32_t now_ms) {
  cur_t_ms_ = now_ms;
  if (len > 0) poll_.on_rx_bytes(now_ms);
  parser_.feed(data, len, now_ms);
}

void Core::on_event_(void* ctx, const plumframe::Event& ev) { static_cast<Core*>(ctx)->on_event(ev); }

void Core::on_event(const plumframe::Event& ev) {
  dump_store(ev);
  poll_.on_event(ev);
  if (ev.status != plumframe::Status::Ok) return;
  have_frame_ = true;
  last_frame_ms_ = ev.t_ms;
  on_frame(ev.frame, ev.t_ms);
}

void Core::on_frame(const plumframe::Frame& f, uint32_t t_ms) {
  switch (f.frame_type) {
    case plumframe::kFrameTypeSensorData:
      // Ramka urwana (decode zwraca false) jest odrzucana w całości, żeby nie mieszać
      // starych i częściowych wartości.
      if (plumframe::decode_sensor_data(f.payload, f.payload_len, &sensor_stage_)) {
        sensor_ = sensor_stage_;
        have_sensor_ = true;
        sensor_ms_ = t_ms;
        ++sensor_frames_;
      } else {
        ++sensor_incomplete_;
      }
      break;
    case plumframe::kFrameTypeProgramVersionResponse: {
      plumframe::ProgramVersion v;
      if (plumframe::decode_program_version(f.payload, f.payload_len, &v)) version_ = v;
      break;
    }
    case plumframe::kFrameTypeRegulatorDataSchemaResponse: {
      const plumframe::SchemaStatus st =
          plumframe::decode_regulator_data_schema(f.payload, f.payload_len, &schema_tmp_);
      if (st != plumframe::SchemaStatus::Ok || schema_tmp_.empty() || f.payload_len > sizeof schema_raw_) {
        if (st != plumframe::SchemaStatus::Ok) ++schema_errors_;
        break;  // jak EcoMAX: zły albo pusty schemat nie zastępuje poprzedniego
      }
      const bool same = schema_raw_len_ == f.payload_len && std::memcmp(schema_raw_, f.payload, f.payload_len) == 0;
      schema_ = schema_tmp_;
      schema_origin_ = SchemaOrigin::Live;
      if (!same) {
        std::memcpy(schema_raw_, f.payload, f.payload_len);
        schema_raw_len_ = f.payload_len;
        schema_dirty_ = true;
        regdata_valid_ = false;
        regdata_mismatch_ = false;
      }
      break;
    }
    case plumframe::kFrameTypeRegulatorData:
      if (schema_.empty()) {
        ++regdata_no_schema_;
        break;
      }
      if (!plumframe::decode_regulator_data(f.payload, f.payload_len, &schema_, &regdata_)) {
        // Schemat nie pasuje do ramki (albo ramka urwana): wartości nie są wiarygodne.
        ++regdata_incomplete_;
        regdata_valid_ = false;
        regdata_mismatch_ = true;
        break;
      }
      ++regdata_frames_;
      regdata_mismatch_ = false;
      regdata_valid_ = regdata_.values_present;  // wersja ≠ 1.0: nic do odczytu
      regdata_ms_ = t_ms;
      break;
    default:
      break;
  }
}

// --- odczyt ------------------------------------------------------------------

bool Core::get_metric(Metric m, uint32_t now_ms, double* out) const {
  const uint8_t id = static_cast<uint8_t>(m);
  const plumframe::Stats& s = parser_.stats();
  if (id >= static_cast<uint8_t>(Metric::FramesOk)) {
    switch (m) {
      case Metric::FramesOk: *out = s.frames_ok; return true;
      case Metric::ErrCrc: *out = s.err_crc; return true;
      case Metric::ErrEnd: *out = s.err_end; return true;
      case Metric::ErrLen: *out = s.err_len; return true;
      case Metric::ErrJunk: *out = s.err_junk; return true;
      case Metric::BytesIn: *out = static_cast<double>(s.bytes_in); return true;
      case Metric::BytesJunk: *out = static_cast<double>(s.bytes_junk); return true;
      case Metric::FrameAgeS:
        if (!have_frame_) return false;
        *out = static_cast<double>(now_ms - last_frame_ms_) / 1000.0;
        return true;
      case Metric::SensorAgeS:
        if (!have_sensor_) return false;
        *out = static_cast<double>(now_ms - sensor_ms_) / 1000.0;
        return true;
      case Metric::DumpUsedPct:
        if (ring_cap_ == 0) return false;
        *out = 100.0 * static_cast<double>(dump_used()) / static_cast<double>(ring_cap_);
        return true;
      case Metric::SchemaEntries: *out = schema_.count; return true;
      case Metric::RegdataBad: *out = regdata_no_schema_ + regdata_incomplete_; return true;
      default: return false;
    }
  }
  if (!have_sensor_ || !fresh(sensor_ms_, now_ms)) return false;
  const plumframe::SensorData& d = sensor_;
  if (id < plumframe::kTemperatureCount) {
    if (!d.has_temperature(id)) return false;
    *out = d.temperatures[id];
    return true;
  }
  switch (m) {
    case Metric::FanPower: if (!d.fan_power.present) return false; *out = d.fan_power.value; return true;
    case Metric::FuelLevel: if (!d.fuel_level.present) return false; *out = d.fuel_level.value; return true;
    case Metric::BoilerLoad: if (!d.boiler_load.present) return false; *out = d.boiler_load.value; return true;
    case Metric::BoilerPower: if (!d.boiler_power.present) return false; *out = d.boiler_power.value; return true;
    case Metric::FuelConsumption:
      if (!d.fuel_consumption.present) return false;
      *out = d.fuel_consumption.value;
      return true;
    case Metric::HeatingTarget: if (!d.has_status(0)) return false; *out = d.statuses[0]; return true;
    case Metric::HeatingStatus: if (!d.has_status(1)) return false; *out = d.statuses[1]; return true;
    case Metric::WaterHeaterTarget: if (!d.has_status(2)) return false; *out = d.statuses[2]; return true;
    case Metric::WaterHeaterStatus: if (!d.has_status(3)) return false; *out = d.statuses[3]; return true;
    case Metric::PendingAlerts:
      if (!d.pending_alerts.present) return false;
      *out = d.pending_alerts.value;
      return true;
    case Metric::LambdaLevel: if (!d.lambda_present) return false; *out = d.lambda_level; return true;
    case Metric::LambdaTarget: if (!d.lambda_present) return false; *out = d.lambda_target; return true;
    case Metric::LambdaState: if (!d.lambda_present) return false; *out = d.lambda_state; return true;
    default: return false;
  }
}

bool Core::get_regdata(uint16_t param_id, uint32_t now_ms, double* out) const {
  if (!regdata_valid_ || !fresh(regdata_ms_, now_ms)) return false;
  // Powtórzony param_id: wygrywa ostatni (jak słownik w PyPlumIO).
  for (size_t i = regdata_.values_count; i-- > 0;) {
    const plumframe::RegValue& v = regdata_.values[i];
    if (v.param_id != param_id) continue;
    switch (v.kind) {
      case plumframe::RegValueKind::Unsigned: *out = static_cast<double>(v.u); return true;
      case plumframe::RegValueKind::Signed: *out = static_cast<double>(v.i); return true;
      case plumframe::RegValueKind::Float: *out = v.f; return true;
      case plumframe::RegValueKind::Bool: *out = v.b ? 1.0 : 0.0; return true;
      default: return false;
    }
  }
  return false;
}

bool Core::get_state(uint32_t now_ms, uint8_t* number) const {
  if (!have_sensor_ || !fresh(sensor_ms_, now_ms) || !sensor_.state.present) return false;
  *number = sensor_.state.value;
  return true;
}

bool Core::get_program_version(char* buf, size_t cap) const {
  if (!version_.present) return false;
  std::snprintf(buf, cap, "%u.%u.%u", static_cast<unsigned>(version_.software[0]),
                static_cast<unsigned>(version_.software[1]), static_cast<unsigned>(version_.software[2]));
  return true;
}

bool Core::get_module_version(size_t i, uint32_t now_ms, char* buf, size_t cap) const {
  if (i >= plumframe::kModuleCount || !have_sensor_ || !fresh(sensor_ms_, now_ms) || !sensor_.modules_present ||
      !sensor_.modules[i].present)
    return false;
  const plumframe::ModuleVersion& m = sensor_.modules[i];
  if (m.has_vendor)
    std::snprintf(buf, cap, "%u.%u.%u.%c%u", m.major, m.minor, m.patch, static_cast<char>(m.vendor_code),
                  m.vendor_version);
  else
    std::snprintf(buf, cap, "%u.%u.%u", m.major, m.minor, m.patch);
  return true;
}

bool Core::get_output(size_t i, uint32_t now_ms, bool* out) const {
  if (!have_sensor_ || !fresh(sensor_ms_, now_ms) || !sensor_.outputs.present || i >= plumframe::kOutputCount)
    return false;
  *out = sensor_.output(i);
  return true;
}

bool Core::get_pump_flag(size_t i, uint32_t now_ms, bool* out) const {
  static const uint32_t masks[] = {plumframe::kFlagHeatingPump, plumframe::kFlagWaterHeaterPump,
                                   plumframe::kFlagCirculationPump, plumframe::kFlagSolarPump};
  if (i >= 4 || !have_sensor_ || !fresh(sensor_ms_, now_ms) || !sensor_.output_flags.present) return false;
  *out = (sensor_.output_flags.value & masks[i]) != 0;
  return true;
}

bool Core::frame_age_ms(uint32_t now_ms, uint32_t* out) const {
  if (!have_frame_) return false;
  *out = now_ms - last_frame_ms_;
  return true;
}

const char* Core::schema_status_text() const {
  if (schema_origin_ == SchemaOrigin::None) return "missing";
  if (regdata_mismatch_) return "mismatch";
  return schema_origin_ == SchemaOrigin::Restored ? "restored" : "live";
}

bool Core::load_schema(const uint8_t* payload, size_t len) {
  if (payload == nullptr || len == 0 || len > sizeof schema_raw_) return false;
  if (plumframe::decode_regulator_data_schema(payload, len, &schema_tmp_) != plumframe::SchemaStatus::Ok ||
      schema_tmp_.empty())
    return false;
  schema_ = schema_tmp_;
  std::memcpy(schema_raw_, payload, len);
  schema_raw_len_ = len;
  schema_origin_ = SchemaOrigin::Restored;
  schema_dirty_ = false;
  regdata_valid_ = false;
  regdata_mismatch_ = false;
  return true;
}

}  // namespace plum_listener

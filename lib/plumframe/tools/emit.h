// Zapis wyników dekoderów jako JSON o kluczach PyPlumIO (ATTR_*). Format wspólny
// z tools/plumframe_oracle.py. Tylko do testów i narzędzi (używa std::string).
#ifndef PLUMFRAME_TOOLS_EMIT_H
#define PLUMFRAME_TOOLS_EMIT_H

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>

#include "plumframe/program_version.h"
#include "plumframe/regulator_data.h"
#include "plumframe/regulator_data_schema.h"
#include "plumframe/sensor_data.h"

namespace pfemit {

inline std::string num(double v) {
  if (std::isnan(v)) return "\"nan\"";
  if (std::isinf(v)) return v > 0 ? "\"inf\"" : "\"-inf\"";
  char b[40];
  std::snprintf(b, sizeof b, "%.9g", v);
  return b;
}
inline std::string uint(unsigned long long v) { return std::to_string(v); }
inline const char* boolean(bool v) { return v ? "true" : "false"; }

inline std::string quote(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"') o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c < 0x20 || c >= 0x7F) {
      char b[8];
      std::snprintf(b, sizeof b, "\\u%04x", c);
      o += b;
    } else o += static_cast<char>(c);
  }
  return o + "\"";
}

// Buduje obiekt/listę z przecinkami.
class List {
 public:
  explicit List(char open = '{') : open_(open) {}
  void raw(const std::string& key, const std::string& value) {
    if (!s_.empty()) s_ += ',';
    s_ += quote(key) + ':' + value;
  }
  void item(const std::string& value) {
    if (!s_.empty()) s_ += ',';
    s_ += value;
  }
  std::string str() const { return std::string(1, open_) + s_ + (open_ == '{' ? '}' : ']'); }
  const std::string& body() const { return s_; }
 private:
  char open_;
  std::string s_;
};

inline std::string hex(const uint8_t* p, size_t n) {
  static const char d[] = "0123456789abcdef";
  std::string o;
  for (size_t i = 0; i < n; ++i) {
    o += d[p[i] >> 4];
    o += d[p[i] & 15];
  }
  return o;
}

inline std::string module_version(const plumframe::ModuleVersion& m) {
  if (!m.present) return "null";
  std::string s = std::to_string(m.major) + "." + std::to_string(m.minor) + "." + std::to_string(m.patch);
  if (m.has_vendor) s += "." + std::string(1, static_cast<char>(m.vendor_code)) + std::to_string(m.vendor_version);
  return quote(s);
}

// Zawartość obiektu "sensors" dla SensorData.
inline std::string sensors_object(const plumframe::SensorData& d) {
  using namespace plumframe;
  List o;
  if (d.frame_versions_present) {
    List fv;
    for (size_t i = 0; i < d.frame_versions_count; ++i)
      fv.raw(std::to_string(d.frame_versions[i].frame_type), uint(d.frame_versions[i].version));
    o.raw("frame_versions", fv.str());
  }
  if (d.state.present) o.raw("state", uint(d.state.value));
  if (d.outputs.present)
    for (size_t i = 0; i < kOutputCount; ++i) o.raw(kOutputNames[i], boolean(d.output(i)));
  if (d.output_flags.present) {
    o.raw("heating_pump_flag", boolean(d.output_flags.value & kFlagHeatingPump));
    o.raw("water_heater_pump_flag", boolean(d.output_flags.value & kFlagWaterHeaterPump));
    o.raw("circulation_pump_flag", boolean(d.output_flags.value & kFlagCirculationPump));
    o.raw("solar_pump_flag", boolean(d.output_flags.value & kFlagSolarPump));
  }
  for (size_t i = 0; i < kTemperatureCount; ++i)
    if (d.has_temperature(i)) o.raw(kTemperatureNames[i], num(d.temperatures[i]));
  for (size_t i = 0; i < kStatusCount; ++i)
    if (d.has_status(i)) o.raw(kStatusNames[i], uint(d.statuses[i]));
  if (d.pending_alerts.present) o.raw("pending_alerts", uint(d.pending_alerts.value));
  if (d.fuel_level.present) o.raw("fuel_level", uint(d.fuel_level.value));
  if (d.transmission.present) o.raw("transmission", uint(d.transmission.value));
  if (d.fan_power.present) o.raw("fan_power", num(d.fan_power.value));
  if (d.boiler_load.present) o.raw("boiler_load", uint(d.boiler_load.value));
  if (d.boiler_power.present) o.raw("boiler_power", num(d.boiler_power.value));
  if (d.fuel_consumption.present) o.raw("fuel_consumption", num(d.fuel_consumption.value));
  if (d.thermostat.present) o.raw("thermostat", uint(d.thermostat.value));
  if (d.modules_present) {
    List m;
    for (size_t i = 0; i < kModuleCount; ++i) m.raw(kModuleNames[i], module_version(d.modules[i]));
    o.raw("modules", m.str());
  }
  if (d.lambda_present) {
    o.raw("lambda_state", uint(d.lambda_state));
    o.raw("lambda_target", uint(d.lambda_target));
    o.raw("lambda_level", num(d.lambda_level));
  }
  if (d.thermostat_sensors_present) {
    List t;
    for (size_t i = 0; i < kMaxThermostats; ++i) {
      const ThermostatSensors& s = d.thermostat_sensors[i];
      if (!s.present) continue;
      List e;
      e.raw("state", uint(s.state));
      e.raw("current_temp", num(s.current_temp));
      e.raw("target_temp", num(s.target_temp));
      e.raw("contacts", boolean(s.contacts));
      e.raw("schedule", boolean(s.schedule));
      t.raw(std::to_string(i), e.str());
    }
    o.raw("thermostat_sensors", t.str());
    o.raw("thermostats_connected", uint(d.thermostats_connected));
    o.raw("thermostats_available", uint(d.thermostats_available));
  }
  if (d.mixer_sensors_present) {
    List t;
    for (size_t i = 0; i < kMaxMixers; ++i) {
      const MixerSensors& s = d.mixer_sensors[i];
      if (!s.present) continue;
      List e;
      e.raw("current_temp", num(s.current_temp));
      e.raw("target_temp", uint(s.target_temp));
      e.raw("pump", boolean(s.pump));
      t.raw(std::to_string(i), e.str());
    }
    o.raw("mixer_sensors", t.str());
    o.raw("mixers_connected", uint(d.mixers_connected));
    o.raw("mixers_available", uint(d.mixers_available));
  }
  return o.str();
}

// Członkowie obiektu wyniku: "complete":..,"sensors":{..}
inline std::string sensor_result_members(const uint8_t* payload, size_t len) {
  plumframe::SensorData d;
  plumframe::decode_sensor_data(payload, len, &d);
  return std::string("\"complete\":") + boolean(d.complete) + ",\"sensors\":" + sensors_object(d);
}

inline std::string version_result_members(const uint8_t* payload, size_t len) {
  plumframe::ProgramVersion v;
  plumframe::decode_program_version(payload, len, &v);
  std::string s = std::string("\"complete\":") + boolean(v.present);
  if (v.present) {
    List o;
    o.raw("software", quote(std::to_string(v.software[0]) + "." + std::to_string(v.software[1]) + "." +
                            std::to_string(v.software[2])));
    o.raw("struct_tag", quote(hex(v.struct_tag, 2)));
    o.raw("struct_version", uint(v.struct_version));
    o.raw("device_id", quote(hex(v.device_id, 2)));
    o.raw("processor_signature", quote(hex(v.processor_signature, 3)));
    s += ",\"version\":" + o.str();
  }
  return s;
}

// ─── RegulatorDataSchema / RegulatorData ────────────────────────────────────

// Całkowite > 2^53 jako napis dziesiętny (JSON i porównywacz używają double).
inline std::string big_int(long long v) {
  const long long lim = 9007199254740992LL;
  return (v > lim || v < -lim) ? "\"" + std::to_string(v) + "\"" : std::to_string(v);
}
inline std::string big_uint(unsigned long long v) {
  return v > 9007199254740992ULL ? "\"" + std::to_string(v) + "\"" : std::to_string(v);
}

// "complete":..[,"regdata_schema":[[param_id,"Klasa"],..]]
inline std::string schema_result_members(const uint8_t* payload, size_t len) {
  plumframe::RegulatorDataSchema s;
  const bool ok = plumframe::decode_regulator_data_schema(payload, len, &s) == plumframe::SchemaStatus::Ok;
  std::string o = std::string("\"complete\":") + boolean(ok);
  if (ok && s.count > 0) {
    List l('[');
    for (size_t i = 0; i < s.count; ++i) {
      List e('[');
      e.item(uint(s.entries[i].param_id));
      e.item(quote(plumframe::data_type_name(s.entries[i].type)));
      l.item(e.str());
    }
    o += ",\"regdata_schema\":" + l.str();
  }
  return o;
}

inline std::string reg_value(const plumframe::RegValue& v) {
  using plumframe::RegValueKind;
  switch (v.kind) {
    case RegValueKind::None: return "null";
    case RegValueKind::Unhandled: return "\"~unhandled\"";
    case RegValueKind::Bool: return boolean(v.b);
    case RegValueKind::Unsigned: return big_uint(v.u);
    case RegValueKind::Signed: return big_int(v.i);
    case RegValueKind::Float: return num(v.f);
  }
  return "null";
}

// Członkowie: "complete", "version", "frame_versions", "regdata" (klucze jak w PyPlumIO;
// regdata: param_id -> wartość, przy powtórzonym param_id wygrywa ostatni).
inline std::string regdata_result_members(const uint8_t* payload, size_t len,
                                          const plumframe::RegulatorDataSchema* schema) {
  plumframe::RegulatorData d;
  plumframe::decode_regulator_data(payload, len, schema, &d);
  std::string o = std::string("\"complete\":") + boolean(d.complete);
  if (d.version_present)
    o += ",\"version\":" + quote(std::to_string(d.version_major) + "." + std::to_string(d.version_minor));
  if (d.frame_versions_present) {
    List fv;
    for (size_t i = 0; i < d.frame_versions_count; ++i)
      fv.raw(std::to_string(d.frame_versions[i].frame_type), uint(d.frame_versions[i].version));
    o += ",\"frame_versions\":" + fv.str();
  }
  if (d.values_present) {
    std::map<unsigned, std::string> m;
    for (size_t i = 0; i < d.values_count; ++i) m[d.values[i].param_id] = reg_value(d.values[i]);
    List r;
    for (const auto& kv : m) r.raw(std::to_string(kv.first), kv.second);
    o += ",\"regdata\":" + r.str();
  }
  return o;
}

}  // namespace pfemit

#endif

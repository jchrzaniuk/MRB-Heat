#include "plumframe/sensor_data.h"

#include <cmath>

#include "plumframe/bytes.h"

namespace plumframe {

const char* const kOutputNames[kOutputCount] = {
    "fan", "feeder", "heating_pump", "water_heater_pump", "circulation_pump", "lighter",
    "alarm", "outer_boiler", "fan2_exhaust", "feeder2", "outer_feeder", "solar_pump",
    "fireplace_pump", "gcz_contact", "blow_fan1", "blow_fan2"};

const char* const kTemperatureNames[kTemperatureCount] = {
    "heating_temp", "feeder_temp", "water_heater_temp", "outside_temp", "return_temp",
    "exhaust_temp", "optical_temp", "upper_buffer_temp", "lower_buffer_temp",
    "upper_solar_temp", "lower_solar_temp", "fireplace_temp", "total_gain",
    "hydraulic_coupler_temp", "exchanger_temp", "air_in_temp", "air_out_temp"};

const char* const kStatusNames[kStatusCount] = {"heating_target", "heating_status",
                                                "water_heater_target", "water_heater_status"};

const char* const kModuleNames[kModuleCount] = {"module_a", "module_b", "module_c",
                                                "ecolambda", "ecoster", "panel"};

namespace {

// Każdy krok zwraca false przy braku bajtów; wtedy dekodowanie staje (jak wyjątek w PyPlumIO).

bool step_frame_versions(Reader& r, SensorData* d) {
  if (!decode_frame_versions(r, &d->frame_versions_count, &d->frame_versions_dropped,
                             d->frame_versions))
    return false;
  d->frame_versions_present = true;
  return true;
}

bool step_temperatures(Reader& r, SensorData* d) {
  uint8_t count;
  if (!r.u8(&count)) return false;
  for (uint8_t i = 0; i < count; ++i) {
    uint8_t index;
    float t;
    if (!r.u8(&index) || !r.f32(&t)) return false;
    if (!std::isnan(t) && index < kTemperatureCount) {
      d->temperatures[index] = t;
      d->temperatures_present |= (1u << index);
    }
  }
  return true;
}

bool step_modules(Reader& r, SensorData* d) {
  ModuleVersion m[kModuleCount];
  for (size_t i = 0; i < kModuleCount; ++i) {
    uint8_t first;
    if (!r.peek_u8(0, &first)) return false;
    if (first != kByteUndefined) {
      if (!r.u8(&m[i].major) || !r.u8(&m[i].minor) || !r.u8(&m[i].patch)) return false;
      m[i].present = true;
      if (i == 0) {  // module_a ma jeszcze kod i numer producenta
        if (!r.u8(&m[i].vendor_code) || !r.u8(&m[i].vendor_version)) return false;
        m[i].has_vendor = true;
      }
    } else {
      r.skip(1);
    }
  }
  for (size_t i = 0; i < kModuleCount; ++i) d->modules[i] = m[i];
  d->modules_present = true;
  return true;
}

bool step_lambda(Reader& r, SensorData* d) {
  uint8_t state;
  if (!r.u8(&state)) return false;
  if (state == kByteUndefined) return true;
  uint8_t target;
  uint16_t level;
  if (!r.u8(&target) || !r.u16(&level)) return false;
  d->lambda_state = state;
  d->lambda_target = target;
  d->lambda_level = static_cast<float>(level) / 10.0f;
  d->lambda_present = true;
  return true;
}

bool step_thermostat_sensors(Reader& r, SensorData* d) {
  uint8_t contacts;
  if (!r.u8(&contacts)) return false;
  if (contacts == kByteUndefined) return true;
  uint8_t thermostats;
  if (!r.u8(&thermostats)) return false;
  ThermostatSensors items[kMaxThermostats];
  uint8_t connected = 0;
  for (unsigned i = 0; i < thermostats; ++i) {
    uint8_t state;
    float cur, tgt;
    if (!r.u8(&state) || !r.f32(&cur) || !r.f32(&tgt)) return false;
    // Maski jak w PyPlumIO: kontakt = bit i, harmonogram = bit i+3 bajtu `contacts`.
    const bool contact = i < 8 && ((contacts >> i) & 1u);
    const bool schedule = i + 3 < 8 && ((contacts >> (i + 3)) & 1u);
    if (std::isnan(cur) || tgt <= 0) continue;  // NaN w tgt przechodzi, jak w PyPlumIO
    ++connected;
    if (i < kMaxThermostats) {
      items[i].present = true;
      items[i].state = state;
      items[i].current_temp = cur;
      items[i].target_temp = tgt;
      items[i].contacts = contact;
      items[i].schedule = schedule;
    }
  }
  for (size_t i = 0; i < kMaxThermostats; ++i) d->thermostat_sensors[i] = items[i];
  d->thermostats_available = thermostats;
  d->thermostats_connected = connected;
  d->thermostat_sensors_present = true;
  return true;
}

bool step_mixer_sensors(Reader& r, SensorData* d) {
  uint8_t mixers;
  if (!r.u8(&mixers)) return false;
  MixerSensors items[kMaxMixers];
  uint8_t connected = 0;
  for (unsigned i = 0; i < mixers; ++i) {
    float cur;
    if (!r.f32(&cur)) return false;
    if (!std::isnan(cur)) {
      uint8_t target, pump_byte;
      if (!r.peek_u8(0, &target) || !r.peek_u8(2, &pump_byte)) return false;
      ++connected;
      if (i < kMaxMixers) {
        items[i].present = true;
        items[i].current_temp = cur;
        items[i].target_temp = target;
        items[i].pump = (pump_byte & 0x01) != 0;
      }
    }
    r.skip(4);
  }
  for (size_t i = 0; i < kMaxMixers; ++i) d->mixer_sensors[i] = items[i];
  d->mixers_available = mixers;
  d->mixers_connected = connected;
  d->mixer_sensors_present = true;
  return true;
}

bool decode_all(Reader& r, SensorData* d) {
  if (!step_frame_versions(r, d)) return false;

  uint8_t state;
  if (!r.u8(&state)) return false;
  d->state_raw = state;
  // Jak PyPlumIO (EXTRA_DEVICE_STATES): 12 (ecoMAX 810P-L TOUCH) i 23 (860P3-O) = STABILIZATION.
  d->state.set((state == 12 || state == 23) ? uint8_t{1} : state);

  uint32_t outputs;
  if (!r.u32(&outputs)) return false;
  d->outputs.set(static_cast<uint16_t>(outputs & 0xFFFFu));

  uint32_t flags;
  if (!r.u32(&flags)) return false;
  d->output_flags.set(flags);

  if (!step_temperatures(r, d)) return false;

  for (size_t i = 0; i < kStatusCount; ++i) {
    uint8_t s;
    if (!r.u8(&s)) return false;
    d->statuses[i] = s;
    d->statuses_present |= static_cast<uint8_t>(1u << i);
  }

  uint8_t alerts;
  if (!r.u8(&alerts)) return false;
  d->pending_alerts.set(alerts);
  r.skip(alerts);  // PyPlumIO pomija same alerty bez sprawdzania granic

  uint8_t fuel;
  if (!r.u8(&fuel)) return false;
  if (fuel != kByteUndefined) d->fuel_level.set(fuel < kFuelLevelOffset ? fuel : static_cast<uint8_t>(fuel - kFuelLevelOffset));

  uint8_t transmission;
  if (!r.u8(&transmission)) return false;
  d->transmission.set(transmission);

  float f;
  if (!r.f32(&f)) return false;
  if (!std::isnan(f)) d->fan_power.set(f);

  uint8_t load;
  if (!r.u8(&load)) return false;
  if (load != kByteUndefined) d->boiler_load.set(load);

  if (!r.f32(&f)) return false;
  if (!std::isnan(f)) d->boiler_power.set(f);

  if (!r.f32(&f)) return false;
  if (!std::isnan(f)) d->fuel_consumption.set(f);

  uint8_t thermostat;
  if (!r.u8(&thermostat)) return false;
  d->thermostat.set(thermostat);

  return step_modules(r, d) && step_lambda(r, d) && step_thermostat_sensors(r, d) &&
         step_mixer_sensors(r, d);
}

}  // namespace

bool decode_sensor_data(const uint8_t* payload, size_t len, SensorData* out) {
  *out = SensorData();
  Reader r(payload, len);
  out->complete = decode_all(r, out);
  return out->complete;
}

}  // namespace plumframe

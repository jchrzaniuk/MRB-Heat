// Dekoder wiadomości SensorData (typ 53), wg PyPlumIO 0.7.11:
// FrameVersionsStructure + SensorDataStructure (structures/frame_versions.py,
// structures/sensor_data.py). Kolejność pól i warunki obecności jak w oryginale.
//
// Defensywnie: za krótki payload nie jest awarią. Dekodowanie idzie po kolei
// i przy pierwszym brakującym bajcie staje: pola wcześniejsze zostają, reszta
// ma present == false, a `complete` == false. (PyPlumIO w tym miejscu rzuca
// FrameDataError i gubi wszystko; tu zostaje prefiks.) Grupy, które PyPlumIO
// przypisuje „wszystko albo nic” (frame_versions, modules, lambda,
// thermostat_sensors, mixer_sensors), przy urwaniu w środku nie są ustawiane.
#ifndef PLUMFRAME_SENSOR_DATA_H
#define PLUMFRAME_SENSOR_DATA_H

#include <cstddef>
#include <cstdint>

#include "plumframe/frame_versions.h"

namespace plumframe {

template <typename T>
struct Opt {
  T value{};
  bool present = false;
  void set(T v) {
    value = v;
    present = true;
  }
};

// Pojemności struktur (PyPlumIO używa słowników bez limitu; patrz README).
constexpr size_t kMaxThermostats = 8;     // indeksy termostatów 0..7
constexpr size_t kMaxMixers = 8;          // indeksy mikserów 0..7

constexpr size_t kOutputCount = 16;
constexpr size_t kTemperatureCount = 17;
constexpr size_t kStatusCount = 4;
constexpr size_t kModuleCount = 6;

// Nazwy pól = ATTR_* z PyPlumIO (structures/sensor_data.py), w kolejności bitów/indeksów.
extern const char* const kOutputNames[kOutputCount];
extern const char* const kTemperatureNames[kTemperatureCount];
extern const char* const kStatusNames[kStatusCount];
extern const char* const kModuleNames[kModuleCount];

// Maski flag wyjść (output_flags).
constexpr uint32_t kFlagHeatingPump = 0x04;
constexpr uint32_t kFlagWaterHeaterPump = 0x08;
constexpr uint32_t kFlagCirculationPump = 0x10;
constexpr uint32_t kFlagSolarPump = 0x800;

constexpr uint8_t kByteUndefined = 0xFF;
constexpr uint8_t kFuelLevelOffset = 101;

// Wersja modułu: "a.b.c", dla module_a dodatkowo ".<znak><numer>" (vendor).
struct ModuleVersion {
  bool present = false;
  uint8_t major = 0, minor = 0, patch = 0;
  bool has_vendor = false;
  uint8_t vendor_code = 0;     // znak (chr) producenta
  uint8_t vendor_version = 0;
};

struct ThermostatSensors {
  bool present = false;
  uint8_t state = 0;
  float current_temp = 0;
  float target_temp = 0;
  bool contacts = false;
  bool schedule = false;
};

struct MixerSensors {
  bool present = false;
  float current_temp = 0;
  uint8_t target_temp = 0;
  bool pump = false;
};

struct SensorData {
  bool complete = false;  // true = zdekodowano całość bez braku bajtów

  // frame_versions (klucz: typ ramki; dubel typu nadpisuje wcześniejszy wpis)
  bool frame_versions_present = false;
  uint8_t frame_versions_count = 0;       // liczba wpisów w `frame_versions`
  uint8_t frame_versions_dropped = 0;     // wpisy pominięte, bo tablica pełna
  FrameVersionEntry frame_versions[kMaxFrameVersions];

  Opt<uint8_t> state;                     // DeviceState (liczba), po mapowaniu stanów 12 i 23 na 1
  uint8_t state_raw = 0;                  // bajt z ramki bez mapowania
  Opt<uint16_t> outputs;                  // bit i = kOutputNames[i]
  Opt<uint32_t> output_flags;             // maski kFlag*
  uint32_t temperatures_present = 0;      // bit i = kTemperatureNames[i] ustawione
  float temperatures[kTemperatureCount] = {};
  uint8_t statuses_present = 0;           // bit i = kStatusNames[i]
  uint8_t statuses[kStatusCount] = {};
  Opt<uint8_t> pending_alerts;
  Opt<uint8_t> fuel_level;                // po odjęciu przesunięcia 101
  Opt<uint8_t> transmission;
  Opt<float> fan_power;
  Opt<uint8_t> boiler_load;
  Opt<float> boiler_power;
  Opt<float> fuel_consumption;
  Opt<uint8_t> thermostat;

  bool modules_present = false;
  ModuleVersion modules[kModuleCount];

  bool lambda_present = false;
  uint8_t lambda_state = 0;
  uint8_t lambda_target = 0;
  float lambda_level = 0;                 // u16 / 10

  bool thermostat_sensors_present = false;
  uint8_t thermostats_available = 0;      // bajt „liczba termostatów”
  uint8_t thermostats_connected = 0;      // ile miało ważne odczyty (także indeksy >= kMaxThermostats)
  ThermostatSensors thermostat_sensors[kMaxThermostats];

  bool mixer_sensors_present = false;
  uint8_t mixers_available = 0;
  uint8_t mixers_connected = 0;
  MixerSensors mixer_sensors[kMaxMixers];

  bool output(size_t i) const { return outputs.present && i < kOutputCount && ((outputs.value >> i) & 1u); }
  bool has_temperature(size_t i) const { return i < kTemperatureCount && ((temperatures_present >> i) & 1u); }
  bool has_status(size_t i) const { return i < kStatusCount && ((statuses_present >> i) & 1u); }
};

// Dekoduje payload ramki typu 53. Zawsze wypełnia *out (najpierw zeruje).
// Zwraca out->complete.
bool decode_sensor_data(const uint8_t* payload, size_t len, SensorData* out);

}  // namespace plumframe

#endif

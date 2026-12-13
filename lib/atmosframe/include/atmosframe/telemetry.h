// atmosframe/telemetry: dekodowanie treści ramek ATMOSNET (kotły ATMOS) na obserwacje.
// Bez alokacji na stercie, bez wyjątków, bez zależności od ESPHome/Arduino.
//
// Decoder dostaje poprawne ramki z Parsera (Status::Ok) i oddaje przez funkcję zwrotną
// obserwacje: klucz + kanał (0 = brak kanału, 1..5) + wartość (liczba albo flaga) + adres
// źródła ramki; zegar rtc jest osobną strukturą. Zachowanie odpowiada
// pyatmos_serial.telemetry.pipeline.TelemetryPipeline.decode z py-atmos-serial 61c5e27
// (patrz NOTICE), z wyjątkiem rozpoznawania odpowiedzi identyfikacyjnych (FF080C), które
// tu nie są dekodowane.
//
// Źródła obserwacji (rodzaj ramki, adres):
//   1  0B0001  C0 do WG1000: temperatury zewnętrzne, pomieszczenia, CWU, kocioł, zegar
//   2  FFC0FF  krótkie odpowiedzi (np. ARU) z temperaturą i wilgotnością pomieszczenia
//   1  000010  strony wyświetlacza: linie opisów (okno ostatnich 12 stron)
#ifndef ATMOSFRAME_TELEMETRY_H
#define ATMOSFRAME_TELEMETRY_H

#include <cstddef>
#include <cstdint>

#include "atmosframe/frame.h"

namespace atmosframe {

constexpr uint32_t kAddrDisplay = 0x000010;   // logiczny adres wyświetlacza
constexpr uint32_t kAddrWg1000 = 0x0B0001;    // gniazdo WG1000 (ramki C0 od kotła)
constexpr uint32_t kAddrC0Reply = 0xFFC0FF;   // wspólny adres krótkich odpowiedzi

// Okno stron wyświetlacza: tyle ostatnich stron jest sklejanych przy szukaniu linii
// przeciętych między ramkami (_DISPLAY_WINDOW z py-atmos-serial).
constexpr size_t kDisplayWindow = 12;
// Największy obszar rekordów jednej strony: payload 256 B minus koperta (>= 6 B).
constexpr size_t kMaxDisplayRegion = kMaxPayload - 6;
// Pojemność jednego wsadu obserwacji z jednej strony wyświetlacza (unikalne klucz+kanał).
constexpr size_t kMaxBatch = 64;

enum class Key : uint8_t {
  BoilerTemp,
  BufferTemp,
  DhwTemp,
  FlueTemp,
  OutdoorTemp,
  OutdoorTempAvg,
  OutdoorTempMin,
  OutdoorTempMax,
  AuxTemp1,  // AuxTemp1..AuxTemp5 muszą być kolejno
  AuxTemp2,
  AuxTemp3,
  AuxTemp4,
  AuxTemp5,
  BufferBottomTemp,
  BoilerReturnTemp,
  SolarReturnTemp,
  SolarTankTemp,
  SolarCollectorTemp,
  BurnerHours,
  FlowTemp,
  FlowSetpoint,
  MixerPosition,
  RoomTemp,
  RoomHumidity,
  RoomSetpoint,
  ComfortSetpoint,
  ReducedSetpoint,
  BoilerPump,  // od tego klucza wartość jest flagą (Observation::flag)
  FlueFan,
  Burner,
  CircuitPump,
  SolarPump,
  Count
};
constexpr size_t kKeyCount = static_cast<size_t>(Key::Count);

// "boiler_temp", "outdoor_temp_avg", "aux_temp_1" itd. (klucze obserwacji z py-atmos-serial).
const char* key_name(Key k);
// true dla kluczy z flagą włącz/wyłącz (pompy, wentylator spalin, palnik).
bool key_is_flag(Key k);

struct Observation {
  Key key = Key::BoilerTemp;
  uint8_t channel = 0;     // 0 = bez kanału; 1..5 obwód (5 = CWU przy comfort_setpoint)
  bool flag = false;       // wartość dla kluczy flagowych (key_is_flag)
  double value = 0.0;      // wartość dla pozostałych (°C, %, h); double, żeby zgadzać się z Pythonem co do bitu
  uint32_t source_address = 0;
};

// Zegar z bloku 3 ramki C0 (pola tak jak na magistrali, bez sprawdzania zakresów).
struct Rtc {
  uint8_t flags = 0;
  uint8_t hour = 0;
  uint8_t minute = 0;
  uint8_t second = 0;
  uint8_t day = 0;
  uint8_t month = 0;
  uint16_t year = 0;
  uint8_t weekday = 0;
  uint32_t source_address = 0;
};

using ObservationHandler = void (*)(void* ctx, const Observation& obs);
using RtcHandler = void (*)(void* ctx, const Rtc& rtc);

// Słowo 16-bitowe ATMOS jako °C albo %RH: round(raw * 10 / 64) / 10 - 64
// (zaokrąglenie połówek do parzystej, jak round() w Pythonie). Wynik dokładnie jak w Pythonie.
double half_to_quantity(uint16_t raw);

// Dekoder treści ramek. Trzyma okno ostatnich kDisplayWindow stron wyświetlacza
// (stały bufor wewnątrz obiektu, ok. 3 kB). Callbacki są wywoływane synchronicznie
// z feed(), w kolejności jak w Pythonie. Callback nie może wywoływać feed() tego dekodera.
class Decoder {
 public:
  Decoder(ObservationHandler on_observation, RtcHandler on_rtc, void* ctx)
      : on_observation_(on_observation), on_rtc_(on_rtc), ctx_(ctx) {}

  // Ramka z Parsera (tylko Status::Ok). Nierozpoznane ramki są ignorowane.
  void feed(const Frame& frame);
  // Czyści okno wyświetlacza (np. po resecie parsera).
  void reset();

 private:
  void c0_wg(const Frame& f);
  void c0_reply(const Frame& f);
  void display(const Frame& f);
  void window_push(const uint8_t* region, size_t len);
  void emit(const Observation& o) const {
    if (on_observation_ != nullptr) on_observation_(ctx_, o);
  }

  ObservationHandler on_observation_;
  RtcHandler on_rtc_;
  void* ctx_;
  // Okno: obszary rekordów kolejnych stron jeden za drugim; win_len_[i] to długość i-tej
  // strony (może być 0: strona bez obszaru też zajmuje miejsce w oknie).
  uint8_t win_[kDisplayWindow * kMaxDisplayRegion] = {};
  uint16_t win_len_[kDisplayWindow] = {};
  size_t win_count_ = 0;
  size_t win_total_ = 0;
};

}  // namespace atmosframe

#endif

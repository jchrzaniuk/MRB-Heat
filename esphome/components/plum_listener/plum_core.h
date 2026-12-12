// plum_listener: logika niezależna od ESPHome (domyślnie pasywna, w każdym trybie tylko odczyt).
//
// Karmienie parsera bajtami, rozdział ramek wg typu na dekodery z lib/plumframe,
// stan modelu, statystyki, zrzut ramek do bufora kołowego i obsługa schematu
// RegulatorData (w tym jego surowy payload do trwałego zapisu). Zero nagłówków ESPHome.
//
// Domyślnie klasa tylko przyjmuje bajty i niczego nie produkuje do nadania. Po
// enable_polling() take_tx() oddaje ramki do nadania wyłącznie z plumframe::ReadOnlyClient,
// czyli typów 25, 85, 176, 192 (odpytywanie tylko do odczytu, żadnego sterowania). Core nie
// ma API przyjmującego dowolną ramkę do nadania. Nadane ramki trafiają do zrzutu jako
// linie komentarza `#TX <t_ms> <hex>`.
//
// Wątki: klasa nie ma blokad. Wywołujący (warstwa ESPHome) serializuje feed(),
// get_*() i dump_*() (wątek pętli głównej vs wątek serwera HTTP).
//
// Licencja: MIT (c) Jakub Chrzaniuk.
#ifndef PLUM_LISTENER_CORE_H
#define PLUM_LISTENER_CORE_H

#include <cstddef>
#include <cstdint>

#include "plumframe/dump.h"
#include "plumframe/frame.h"
#include "plumframe/frame_types.h"
#include "plumframe/program_version.h"
#include "plumframe/read_only_client.h"
#include "plumframe/regulator_data.h"
#include "plumframe/regulator_data_schema.h"
#include "plumframe/sensor_data.h"

namespace plum_listener {

// Wartości liczbowe wystawiane jako czujniki. 0..16 = temperatury w kolejności
// plumframe::kTemperatureNames (klucze ATTR_* z PyPlumIO).
enum class Metric : uint8_t {
  TempBase = 0,  // + indeks w kTemperatureNames (0..16)

  FanPower = 32,
  FuelLevel,
  BoilerLoad,
  BoilerPower,
  FuelConsumption,
  HeatingTarget,
  HeatingStatus,
  WaterHeaterTarget,
  WaterHeaterStatus,
  PendingAlerts,
  LambdaLevel,
  LambdaTarget,
  LambdaState,

  // Diagnostyka (zawsze dostępna; wiek ramki dopiero po pierwszej ramce)
  FramesOk = 64,
  ErrCrc,
  ErrEnd,
  ErrLen,
  ErrJunk,
  BytesIn,
  BytesJunk,
  FrameAgeS,       // sekundy od ostatniej poprawnej ramki
  SensorAgeS,      // sekundy od ostatniego SensorData
  DumpUsedPct,     // zajętość bufora zrzutu, 0..100
  SchemaEntries,   // liczba wpisów aktualnego schematu RegulatorData
  RegdataBad,      // RegulatorData niezdekodowane (brak schematu / niepasujący schemat)
};

inline Metric metric_temperature(size_t i) { return static_cast<Metric>(static_cast<uint8_t>(Metric::TempBase) + i); }

enum class SchemaOrigin : uint8_t {
  None,      // brak schematu
  Restored,  // wczytany z pamięci trwałej, jeszcze nie widziany na magistrali
  Live,      // odebrany z magistrali (ramka 213)
};

// Nazwy stanów jak DeviceState w PyPlumIO (małe litery); nullptr dla nieznanego.
const char* device_state_name(uint8_t state);

// Bramka częstotliwości publikacji. Nie zna typu wartości: wywołujący mówi, czy
// wartość się zmieniła. Publikuje: za pierwszym razem; przy zmianie, gdy od
// ostatniej publikacji minęło >= min_ms; bez zmiany, gdy minęło >= max_ms (0 = nigdy).
class PublishGate {
 public:
  void configure(uint32_t min_ms, uint32_t max_ms) {
    min_ms_ = min_ms;
    max_ms_ = max_ms;
  }
  bool due(bool changed, uint32_t now_ms) {
    bool go = false;
    if (!published_) {
      go = true;
    } else {
      const uint32_t el = now_ms - last_ms_;
      if (changed) go = el >= min_ms_;
      else go = max_ms_ != 0 && el >= max_ms_;
    }
    if (go) {
      published_ = true;
      last_ms_ = now_ms;
    }
    return go;
  }
  void reset() { published_ = false; }

 private:
  uint32_t min_ms_ = 0, max_ms_ = 0, last_ms_ = 0;
  bool published_ = false;
};

// Kursor odczytu zrzutu (stan trzyma wywołujący, więc odczyt może iść po kawałkach).
struct DumpCursor {
  uint64_t pos = 0;      // bezwzględne przesunięcie następnego rekordu
  size_t line_off = 0;   // ile bajtów bieżącej linii już oddano
  uint8_t phase = 0;     // 0 nagłówek, 1 rekordy, 2 znacznik obcięcia, 3 koniec
  plumframe::DumpBudget budget;
  bool done() const { return phase == 3; }
};

class Core {
 public:
  Core();

  // --- zrzut ---------------------------------------------------------------
  // Bufor kołowy na rekordy (8 B nagłówka + bajty zdarzenia). Pamięć należy do
  // wywołującego i musi żyć dłużej niż Core. cap < kMinDumpBuffer wyłącza zrzut.
  static constexpr size_t kMinDumpBuffer = plumframe::kMaxFrameSize + 8 + 64;
  void set_dump_buffer(uint8_t* buf, size_t cap);
  size_t dump_capacity() const { return ring_cap_; }
  size_t dump_used() const { return static_cast<size_t>(ring_head_ - ring_tail_); }
  uint32_t dump_overwritten() const { return dump_overwritten_; }  // rekordów wyparte z bufora
  void dump_clear();

  // Zrzut w formacie plumframe/dump.h (t_ms status hex). Bufor kołowy zachowuje
  // NAJNOWSZE zdarzenia: gdy starsze wyparto, zrzut zaczyna się komentarzem.
  // limit_bytes = 0: bez limitu; inaczej zrzut kończy się linią #TRUNCATED
  // (DumpBudget), a limit nie obejmuje komentarza nagłówka.
  void dump_begin(DumpCursor* c, size_t limit_bytes) const;
  // Zapisuje do out najwyżej cap bajtów, zwraca ile. 0 + c->done() = koniec.
  // Bez NUL. Nie zmienia zawartości bufora zrzutu, tylko kursor i bufory robocze.
  size_t dump_read(DumpCursor* c, char* out, size_t cap);
  // Po pełnym odczycie: odrzuca to, co kursor już oddał (nic nowszego nie ginie).
  void dump_clear_through(const DumpCursor& c);

  // --- wejście -------------------------------------------------------------
  // Karmi parser surowymi bajtami z UART-a. now_ms = millis().
  void feed(const uint8_t* data, size_t len, uint32_t now_ms);

  // --- odpytywanie tylko do odczytu (domyślnie wyłączone) -------------------
  // Włącza klienta ecoNET: okno nasłuchu listen_ms od now_ms, potem tylko ramki 25/85/176/192.
  void enable_polling(uint32_t now_ms, uint32_t listen_ms);
  bool polling_enabled() const { return poll_.enabled(); }
  plumframe::PollState polling_state() const { return poll_.state(); }
  // "passive" | "listening" | "active" | "blocked_econet".
  const char* polling_state_text() const { return plumframe::poll_state_name(poll_.state()); }
  const plumframe::ReadOnlyClient& polling() const { return poll_; }
  // Ramka do nadania (0 = nic). Najwyżej jedna naraz; wywołujący nadaje ją od razu.
  // Zapisuje linię #TX do zrzutu. Pojemność out >= plumframe::kPollMaxTxFrame.
  size_t take_tx(uint8_t* out, size_t cap, uint32_t now_ms);

  // --- odczyt modelu -------------------------------------------------------
  // Czas bez SensorData/RegulatorData dłuższy niż timeout = dane niedostępne. 0 = bez limitu.
  void set_stale_timeout_ms(uint32_t ms) { stale_ms_ = ms; }
  // false = brak danych (nigdy nie 0 w zastępstwie).
  bool get_metric(Metric m, uint32_t now_ms, double* out) const;
  bool get_regdata(uint16_t param_id, uint32_t now_ms, double* out) const;
  // Stan kotła (nazwa) i jego numer (po mapowaniu 12/23 → 1). false = brak.
  bool get_state(uint32_t now_ms, uint8_t* number) const;
  // Wersje tekstem "a.b.c" (moduł A z producentem: "a.b.c.K1"). false = brak.
  bool get_program_version(char* buf, size_t cap) const;
  bool get_module_version(size_t module_index, uint32_t now_ms, char* buf, size_t cap) const;
  // Wyjście przekaźnikowe (bit w kOutputNames). false = brak.
  bool get_output(size_t output_index, uint32_t now_ms, bool* out) const;
  bool get_pump_flag(size_t i, uint32_t now_ms, bool* out) const;  // 0 heating, 1 water_heater, 2 circulation, 3 solar

  // Czas od ostatniej poprawnej ramki (ms); false = jeszcze żadnej.
  bool frame_age_ms(uint32_t now_ms, uint32_t* out) const;

  // Status schematu: "missing" | "restored" | "live" | "mismatch" (schemat nie pasuje do RegulatorData).
  const char* schema_status_text() const;
  SchemaOrigin schema_origin() const { return schema_origin_; }
  size_t schema_entries() const { return schema_.count; }

  // --- trwałość schematu ---------------------------------------------------
  // Wczytuje surowy payload zapisany wcześniej (dekoder jak dla ramki 213).
  bool load_schema(const uint8_t* payload, size_t len);
  // Nowy, inny niż zapisany schemat z magistrali czeka na zapis.
  bool schema_dirty() const { return schema_dirty_; }
  const uint8_t* schema_raw(size_t* len) const {
    *len = schema_raw_len_;
    return schema_raw_;
  }
  void schema_saved() { schema_dirty_ = false; }

  // --- statystyki ----------------------------------------------------------
  const plumframe::Stats& stats() const { return parser_.stats(); }
  uint32_t sensor_frames() const { return sensor_frames_; }
  uint32_t regdata_frames() const { return regdata_frames_; }
  uint32_t sensor_incomplete() const { return sensor_incomplete_; }
  uint32_t regdata_incomplete() const { return regdata_incomplete_; }
  uint32_t regdata_no_schema() const { return regdata_no_schema_; }
  uint32_t schema_errors() const { return schema_errors_; }

 private:
  static void on_event_(void* ctx, const plumframe::Event& ev);
  void on_event(const plumframe::Event& ev);
  void on_frame(const plumframe::Frame& f, uint32_t t_ms);
  void dump_store(const plumframe::Event& ev);
  void dump_store_tx(uint32_t t_ms, const uint8_t* raw, size_t n);
  void dump_put(uint32_t t_ms, uint8_t status, const uint8_t* raw, size_t n);
  void ring_read(uint64_t abs, uint8_t* out, size_t n) const;
  void ring_write(uint64_t abs, const uint8_t* in, size_t n);
  bool fresh(uint32_t then_ms, uint32_t now_ms) const { return stale_ms_ == 0 || now_ms - then_ms <= stale_ms_; }

  plumframe::Parser parser_;
  plumframe::ReadOnlyClient poll_;

  // model
  plumframe::SensorData sensor_;
  plumframe::SensorData sensor_stage_;
  bool have_sensor_ = false;
  uint32_t sensor_ms_ = 0;
  plumframe::ProgramVersion version_;
  plumframe::RegulatorDataSchema schema_;
  plumframe::RegulatorDataSchema schema_tmp_;
  plumframe::RegulatorData regdata_;
  bool regdata_valid_ = false;
  bool regdata_mismatch_ = false;
  uint32_t regdata_ms_ = 0;
  SchemaOrigin schema_origin_ = SchemaOrigin::None;
  uint8_t schema_raw_[plumframe::kMaxFrameSize] = {};
  size_t schema_raw_len_ = 0;
  bool schema_dirty_ = false;

  uint32_t stale_ms_ = 0;
  bool have_frame_ = false;
  uint32_t last_frame_ms_ = 0;
  uint32_t cur_t_ms_ = 0;
  uint32_t sensor_frames_ = 0, regdata_frames_ = 0;
  uint32_t sensor_incomplete_ = 0, regdata_incomplete_ = 0, regdata_no_schema_ = 0, schema_errors_ = 0;

  // zrzut: bufor kołowy rekordów
  uint8_t* ring_ = nullptr;
  size_t ring_cap_ = 0;
  uint64_t ring_head_ = 0;  // bezwzględne przesunięcie końca (następny zapis)
  uint64_t ring_tail_ = 0;  // bezwzględne przesunięcie najstarszego rekordu
  uint32_t dump_overwritten_ = 0;
  uint8_t rec_scratch_[plumframe::kMaxFrameSize] = {};
  char line_scratch_[plumframe::kDumpMaxLine + 2] = {};
};

}  // namespace plum_listener

#endif

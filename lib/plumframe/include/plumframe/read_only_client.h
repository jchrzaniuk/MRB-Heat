// Klient ecoNET (0x56) tylko do odczytu: decyduje, czy i co wsad może nadać na magistralę.
// Czysta logika: bez ESPHome, bez sterty, bez wyjątków. Wejście: zdarzenia parsera i czas,
// wyjście: co najwyżej jedna ramka naraz (take_tx).
//
// Zasada nadrzędna: wsad może zbudować i nadać WYŁĄCZNIE ramki typów z kPollAllowedTypes
// {25, 85, 176, 192}, zawsze od 0x56 (typ nadawcy 48, wersja 5) do ecoMAX 0x45:
//
//   25  StartMaster (pusty)             po oknie nasłuchu, gdy brak SensorData; ponawiane z limitem
//   85  RegulatorDataSchemaRequest      gdy jest SensorData, a brak schematu na żywo (live)
//   176 DeviceAvailable                 tylko jako odpowiedź na CheckDevice (48) od 0x45 do 0x56
//   192 ProgramVersion                  tylko jako odpowiedź na ProgramVersion (64) od 0x45 do 0x56
//
// Wymuszone w jednym miejscu: jedyna ścieżka budowania ramki to wewnętrzna funkcja w
// read_only_client.cpp, która odrzuca typ spoza listy. Klasa nie ma API przyjmującego
// dowolny typ ramki. Brak sterowania kotłem: nie ma tu 24, 49-52, 54-59, 61, 93, 97, 112.
//
// Bezpieczeństwo magistrali:
//  - Passive: nic nie nadaje (domyślnie, dopóki nie wywołano start()).
//  - Listening: okno nasłuchu po start() (domyślnie 60 s): nic nie nadaje.
//  - BlockedEcoNet: pojawiła się ramka od 0x56, której wsad nie nadał (echo własnej ramki
//    bajt w bajt w ciągu kPollEchoWindowMs to nie obcy), albo ramka 176/192 od kogoś innego:
//    nadawanie wyłączone do restartu.
//  - Active: odpowiedzi 176/192 zaraz po zapytaniu; ramki własne (25, 85) dopiero po
//    kPollQuietMs ciszy od ostatniego odebranego bajtu. Odstęp między nadaniami >= kPollTxGapMs.
//
// Licencja: MIT (c) Jakub Chrzaniuk.
#ifndef PLUMFRAME_READ_ONLY_CLIENT_H
#define PLUMFRAME_READ_ONLY_CLIENT_H

#include <cstddef>
#include <cstdint>

#include "plumframe/frame.h"

namespace plumframe {

constexpr uint8_t kPollSender = 0x56;      // ecoNET
constexpr uint8_t kPollSenderType = 48;
constexpr uint8_t kPollEconetVersion = 5;
constexpr uint8_t kPollRecipient = 0x45;   // ecoMAX

// Jedyne typy ramek, jakie wsad może nadać.
constexpr uint8_t kPollAllowedTypes[] = {25, 85, 176, 192};
constexpr size_t kPollAllowedTypeCount = sizeof(kPollAllowedTypes) / sizeof(kPollAllowedTypes[0]);

constexpr bool poll_type_allowed(uint8_t type) {
  for (size_t i = 0; i < kPollAllowedTypeCount; ++i)
    if (kPollAllowedTypes[i] == type) return true;
  return false;
}
static_assert(kPollAllowedTypeCount == 4, "lista dozwolonych typów to dokładnie 4 pozycje");
static_assert(poll_type_allowed(25) && poll_type_allowed(85) && poll_type_allowed(176) && poll_type_allowed(192),
              "StartMaster, schemat, DeviceAvailable i ProgramVersion muszą być dozwolone");
static_assert(!poll_type_allowed(24) && !poll_type_allowed(51) && !poll_type_allowed(59) &&
                  !poll_type_allowed(112) && !poll_type_allowed(93) && !poll_type_allowed(52),
              "StopMaster i zapisy/sterowanie nie mogą być dozwolone");

constexpr uint32_t kPollDefaultListenMs = 60000;  // okno nasłuchu po starcie
constexpr uint32_t kPollQuietMs = 30;             // cisza przed ramką własną (25, 85)
constexpr uint32_t kPollTxGapMs = 20;             // minimalny odstęp między nadaniami
constexpr uint32_t kPollEchoWindowMs = 50;        // echo własnej ramki w tym czasie to nie obcy
constexpr uint32_t kPollResponseTtlMs = 1000;     // stare zapytanie nie dostaje już odpowiedzi
constexpr uint32_t kPollSensorLossMs = 10000;     // tyle bez SensorData = trzeba StartMaster
constexpr size_t kPollMaxTxFrame = 64;            // pojemność bufora na jedną nadawaną ramkę

enum class PollState : uint8_t {
  Passive,        // wyłączony (domyślnie)
  Listening,      // okno nasłuchu, nic nie nadaje
  Active,         // może nadawać 4 dozwolone typy
  BlockedEcoNet,  // wykryto ecoNET300 (obca ramka 0x56 lub 176/192): bez nadawania do restartu
};

// "passive", "listening", "active", "blocked_econet".
const char* poll_state_name(PollState s);

class ReadOnlyClient {
 public:
  // Włącza tryb: otwiera okno nasłuchu na listen_ms od now_ms.
  void start(uint32_t now_ms, uint32_t listen_ms = kPollDefaultListenMs);

  // Wywołać przy każdym odebraniu bajtów (jeden raz na porcję), z czasem odbioru.
  void on_rx_bytes(uint32_t now_ms);

  // Wywołać dla każdego zdarzenia parsera (ignoruje wszystko poza Status::Ok).
  void on_event(const Event& ev);

  // Zwraca długość ramki zapisanej do out (0 = nic do nadania). Najwyżej jedna ramka na wywołanie.
  // Wywołujący nadaje ją natychmiast (DE wysoko, zapis, flush, DE nisko).
  size_t take_tx(uint8_t* out, size_t cap, uint32_t now_ms);

  PollState state() const { return state_; }
  bool enabled() const { return state_ != PollState::Passive; }
  bool sensor_seen() const { return have_sd_; }
  bool schema_live() const { return schema_live_; }
  uint32_t tx_total() const { return tx_total_; }
  uint32_t tx_count(uint8_t type) const;  // ile ramek danego (dozwolonego) typu nadano

 private:
  struct Pending {
    bool set = false;
    uint32_t t_ms = 0;
    uint32_t seq = 0;
  };

  void block();
  bool is_echo(const Event& ev) const;
  size_t emit(uint8_t type, const uint8_t* payload, size_t len, uint8_t* out, size_t cap, uint32_t now_ms);

  PollState state_ = PollState::Passive;
  uint32_t start_ms_ = 0;
  uint32_t listen_ms_ = kPollDefaultListenMs;

  bool have_rx_ = false;
  uint32_t last_rx_ms_ = 0;

  bool have_tx_ = false;
  uint32_t last_tx_ms_ = 0;
  uint8_t last_tx_[kPollMaxTxFrame] = {};
  size_t last_tx_len_ = 0;
  bool echo_expected_ = false;

  bool queried_ = false;  // regulator już pytał 0x56 (w oknie nasłuchu)
  Pending pending_device_;   // odpowiedź 176
  Pending pending_version_;  // odpowiedź 192
  uint32_t seq_ = 0;

  bool have_sd_ = false;
  uint32_t last_sd_ms_ = 0;
  bool schema_live_ = false;

  uint32_t next_sm_ms_ = 0;
  uint8_t sm_attempts_ = 0;
  uint32_t next_schema_ms_ = 0;
  uint8_t schema_attempts_ = 0;

  uint32_t tx_total_ = 0;
  uint32_t tx_by_type_[kPollAllowedTypeCount] = {};
};

}  // namespace plumframe

#endif

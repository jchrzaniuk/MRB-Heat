// atmos_listener: logika niezależna od ESPHome (tylko nasłuch, nic nie nadaje).
//
// Karmienie parsera bajtami z UART-a, dekodowanie ramek ATMOSNET biblioteką lib/atmosframe,
// ostatnia wartość każdej pary (klucz, kanał) ze znacznikiem czasu, statystyki ramek.
// Zero nagłówków ESPHome i zero sterty (obiekt ma stałe tablice, ok. 8 kB). Core nie ma
// żadnego API do nadawania.
//
// Wątki: klasa nie ma blokad; wszystko dzieje się w pętli głównej ESPHome.
//
// Licencja: MIT (c) Jakub Chrzaniuk.
#ifndef ATMOS_LISTENER_CORE_H
#define ATMOS_LISTENER_CORE_H

#include <cstddef>
#include <cstdint>

#include "atmosframe/frame.h"
#include "atmosframe/telemetry.h"

namespace atmos_listener {

constexpr uint8_t kChannels = 6;  // kanały 0..5 (0 = bez kanału)

// Liczniki diagnostyczne (wartości od uruchomienia).
enum class Diag : uint8_t { FramesOk, ErrHeaderCrc, ErrPayloadCrc, ErrKind, ErrJunk };

// Reguła publikacji: kiedy wystawić wartość do encji. Publikuje za pierwszym razem; przy
// zmianie, gdy od ostatniej publikacji minęło >= min_ms; bez zmiany, gdy minęło >= max_ms
// (0 = nigdy). Ta sama semantyka co w plum_listener.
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
      go = changed ? el >= min_ms_ : (max_ms_ != 0 && el >= max_ms_);
    }
    if (go) {
      published_ = true;
      last_ms_ = now_ms;
    }
    return go;
  }

 private:
  uint32_t min_ms_ = 0, max_ms_ = 0, last_ms_ = 0;
  bool published_ = false;
};

class Core {
 public:
  Core();

  // Wartość starsza niż to jest niedostępna (0 = bez limitu). Dotyczy też data_fresh.
  void set_stale_timeout_ms(uint32_t ms) { stale_ms_ = ms; }

  // Bajty z UART-a; now_ms = millis().
  void feed(const uint8_t* data, size_t len, uint32_t now_ms);

  // Ostatnia wartość liczbowa pary (klucz, kanał); false, gdy jej nie było albo jest przeterminowana.
  bool get_value(atmosframe::Key key, uint8_t channel, uint32_t now_ms, double* out) const;
  // Jak wyżej dla kluczy flagowych (pompy, wentylator spalin, palnik).
  bool get_flag(atmosframe::Key key, uint8_t channel, uint32_t now_ms, bool* out) const;

  // Zegar kotła z ostatniej ramki C0 (bez kontroli przeterminowania).
  bool get_rtc(atmosframe::Rtc* out) const {
    if (!have_rtc_) return false;
    *out = rtc_;
    return true;
  }

  // Wiek ostatniej poprawnej ramki; false przed pierwszą ramką.
  bool frame_age_ms(uint32_t now_ms, uint32_t* age) const;
  // true, gdy była ramka i nie jest starsza niż timeout.
  bool data_fresh(uint32_t now_ms) const;

  uint32_t diag(Diag d) const;
  const atmosframe::Stats& stats() const { return parser_.stats(); }

 private:
  struct Slot {
    double value = 0.0;
    uint32_t t_ms = 0;
    bool flag = false;
    bool valid = false;
  };
  static void on_event(void* ctx, const atmosframe::Event& ev);
  static void on_observation(void* ctx, const atmosframe::Observation& o);
  static void on_rtc(void* ctx, const atmosframe::Rtc& r);
  bool fresh(uint32_t then_ms, uint32_t now_ms) const { return stale_ms_ == 0 || now_ms - then_ms <= stale_ms_; }

  atmosframe::Parser parser_;
  atmosframe::Decoder decoder_;
  Slot slots_[atmosframe::kKeyCount][kChannels];
  atmosframe::Rtc rtc_;
  bool have_rtc_ = false;
  bool have_frame_ = false;
  uint32_t frame_ms_ = 0;
  uint32_t now_ms_ = 0;  // czas bieżącego feed(), dla callbacków
  uint32_t stale_ms_ = 0;
};

}  // namespace atmos_listener

#endif

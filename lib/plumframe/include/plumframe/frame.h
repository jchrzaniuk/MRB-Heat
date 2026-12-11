// plumframe: ramkowanie strumieniowe magistrali Plum ecoMAX (RS-485, 115200 8N1).
// Bez alokacji na stercie, bez wyjątków, bez zależności od ESPHome/Arduino.
#ifndef PLUMFRAME_FRAME_H
#define PLUMFRAME_FRAME_H

#include <cstddef>
#include <cstdint>

namespace plumframe {

constexpr uint8_t kFrameStart = 0x68;
constexpr uint8_t kFrameEnd = 0x16;
constexpr size_t kHeaderSize = 7;    // 0x68, rozmiar (2, LE), odbiorca, nadawca, typ nadawcy, wersja
constexpr size_t kMinFrameSize = 10;  // nagłówek + typ ramki + suma + 0x16 (PyPlumIO MIN_FRAME_LENGTH)

// Maksymalny rozmiar ramki (cała ramka, od 0x68 do 0x16). Domyślnie 1000 =
// MAX_FRAME_LENGTH z PyPlumIO 0.7.11 (stream.py). Można zmienić makrem
// PLUMFRAME_MAX_FRAME_SIZE przed włączeniem nagłówka; ta wartość jest też
// rozmiarem bufora parsera.
#ifndef PLUMFRAME_MAX_FRAME_SIZE
#define PLUMFRAME_MAX_FRAME_SIZE 1000
#endif
static_assert(PLUMFRAME_MAX_FRAME_SIZE >= 10 && PLUMFRAME_MAX_FRAME_SIZE <= 65535,
              "PLUMFRAME_MAX_FRAME_SIZE poza zakresem 10..65535");
constexpr size_t kMaxFrameSize = PLUMFRAME_MAX_FRAME_SIZE;

// Serie śmieci wychodzą w kawałkach po najwyżej kJunkChunk bajtów (patrz Event::junk_cont,
// Event::junk_more), więc nic się nie gubi, a parser nie potrzebuje bufora na całą serię.
// Kawałki mają stałe granice liczone od początku serii (pełne kawałki po kJunkChunk,
// reszta w ostatnim), niezależne od pocięcia wejścia. Nadpisanie: -DPLUMFRAME_JUNK_CHUNK=N.
#ifndef PLUMFRAME_JUNK_CHUNK
#define PLUMFRAME_JUNK_CHUNK 64
#endif
static_assert(PLUMFRAME_JUNK_CHUNK >= 1 && PLUMFRAME_JUNK_CHUNK <= 65535,
              "PLUMFRAME_JUNK_CHUNK poza zakresem 1..65535");
constexpr size_t kJunkChunk = PLUMFRAME_JUNK_CHUNK;

enum class Status : uint8_t {
  Ok,    // kompletna ramka z dobrą sumą i 0x16
  Crc,   // zła suma kontrolna
  End,   // brak 0x16 na końcu
  Len,   // rozmiar z nagłówka poza zakresem [kMinFrameSize, kMaxFrameSize]
  Junk,  // bajty między ramkami (seria bez 0x68)
};

// "ok", "crc", "end", "len", "junk".
const char* status_name(Status s);
bool status_from_name(const char* name, size_t len, Status* out);

struct Frame {
  uint8_t recipient = 0;
  uint8_t sender = 0;
  uint8_t sender_type = 0;      // "econet_type" w PyPlumIO (zwykle 48)
  uint8_t econet_version = 0;   // zwykle 5
  uint8_t frame_type = 0;
  const uint8_t* payload = nullptr;  // wskazuje w bufor wejściowy/parsera
  size_t payload_len = 0;
};

// Sprawdza kompletną ramkę `raw` (n bajtów): zwraca Ok i wypełnia *out albo
// Len/End/Crc. Kolejność sprawdzeń jak w tools/plum_sim.py: rozmiar, 0x16, suma.
Status parse_frame(const uint8_t* raw, size_t n, Frame* out);

// Suma kontrolna: XOR bajtów od 0x68 do bajtu przed sumą (PyPlumIO bcc()).
uint8_t frame_bcc(const uint8_t* data, size_t n);

// Składa ramkę do `out` (pojemność cap). Zwraca długość albo 0 gdy nie mieści się.
size_t build_frame(uint8_t* out, size_t cap, uint8_t recipient, uint8_t sender,
                   uint8_t sender_type, uint8_t econet_version, uint8_t frame_type,
                   const uint8_t* payload, size_t payload_len);

// Zdarzenie parsera: kompletna ramka albo błąd. Wskaźniki ważne tylko w callbacku.
struct Event {
  Status status = Status::Ok;
  uint32_t t_ms = 0;          // czas przekazany do feed()/flush(), który wywołał zdarzenie
  const uint8_t* raw = nullptr;
  size_t raw_len = 0;         // ile bajtów jest pod `raw`
  size_t total_len = 0;       // ile bajtów dotyczy zdarzenia (Len: 1; Junk: bajty tego kawałka)
  // Tylko Junk: seria = kolejne zdarzenia Junk od junk_cont == false do junk_more == false.
  bool junk_cont = false;     // ten kawałek kontynuuje serię (poprzedni miał junk_more)
  bool junk_more = false;     // po tym kawałku seria trwa (będzie kolejny kawałek)
  Frame frame;                // tylko dla status == Ok
};

struct Stats {
  uint32_t frames_ok = 0;
  uint32_t err_crc = 0;
  uint32_t err_end = 0;
  uint32_t err_len = 0;
  uint32_t err_junk = 0;   // liczba serii śmieci (seria = 1 błąd, niezależnie od liczby kawałków)
  uint64_t bytes_in = 0;
  uint64_t bytes_junk = 0;  // bajty w seriach śmieci
  uint32_t errors() const { return err_crc + err_end + err_len + err_junk; }
};

using EventHandler = void (*)(void* ctx, const Event& ev);

// Parser strumieniowy. Dowolna fragmentacja wejścia daje te same zdarzenia.
//
// Synchronizacja (jak tools/plum_sim.py::FrameParser): szuka 0x68; zły rozmiar,
// brak 0x16 albo zła suma = zdarzenie błędu, odrzucenie JEDNEGO bajtu (0x68)
// i szukanie następnego 0x68, więc ramka ukryta w uszkodzonej odzyskuje się.
// Bajty przed 0x68 to seria "junk": wychodzi w kawałkach po kJunkChunk bajtów
// (pełny kawałek dopiero, gdy dojdzie kolejny bajt serii), ostatni kawałek — gdy seria
// się kończy (kolejny 0x68) albo przy flush(). Nie zależy od granic kawałków wejścia.
// Niedokończona ramka na końcu danych czeka na dalsze bajty (bez timeoutu;
// wywołujący może zrobić reset()).
//
// Callback nie może wywoływać feed()/flush()/reset() tego samego parsera.
class Parser {
 public:
  Parser(EventHandler handler, void* ctx) : handler_(handler), ctx_(ctx) {}

  void feed(const uint8_t* data, size_t len, uint32_t t_ms = 0);
  // Wypycha oczekującą serię śmieci (koniec strumienia/pliku).
  void flush(uint32_t t_ms = 0);
  // Czyści bufor i niewypchnięty kawałek śmieci, liczniki zostają. Jeśli ostatnie
  // zdarzenie Junk miało junk_more, to ta seria już się nie dokończy.
  void reset();

  const Stats& stats() const { return stats_; }
  void clear_stats() { stats_ = Stats(); }
  size_t pending() const { return n_; }  // bajty niedokończonej ramki w buforze

 private:
  void process(uint32_t t_ms);
  void emit(Status st, uint32_t t_ms, const uint8_t* raw, size_t raw_len, size_t total);
  void junk_add(const uint8_t* p, size_t n, uint32_t t_ms);
  void junk_emit(uint32_t t_ms, bool more);
  void junk_flush(uint32_t t_ms);

  EventHandler handler_;
  void* ctx_;
  Stats stats_;
  size_t junk_len_ = 0;       // bajty w junk_buf_
  bool junk_cont_ = false;    // następny kawałek kontynuuje serię
  uint8_t junk_buf_[kJunkChunk] = {};
  size_t n_ = 0;
  uint8_t buf_[kMaxFrameSize];  // ostatni element: przepełnienie wyszłoby poza obiekt (widoczne dla ASan)
};

}  // namespace plumframe

#endif

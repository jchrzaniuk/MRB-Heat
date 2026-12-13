// atmosframe: ramkowanie strumieniowe magistrali ATMOSNET (kotły ATMOS, RS-485 57600 8E1).
// Bez alokacji na stercie, bez wyjątków, bez zależności od ESPHome/Arduino.
// Tylko warstwa ramek: payload jest oddawany bez dekodowania.
#ifndef ATMOSFRAME_FRAME_H
#define ATMOSFRAME_FRAME_H

#include <cstddef>
#include <cstdint>

namespace atmosframe {

constexpr uint8_t kSync0 = 0xEE;
constexpr uint8_t kSync1 = 0xBB;
constexpr size_t kHeaderSize = 8;       // EE BB, typ/sekwencja, adres (3 B), długość, CRC-8
constexpr size_t kMaxPayload = 256;     // pole długości = payload - 1, więc 1..256
constexpr size_t kMaxFrameSize = kHeaderSize + kMaxPayload + 2;  // 266; rozmiar bufora parsera

constexpr uint8_t kKindType1 = 0x1;  // ramka z payloadem
constexpr uint8_t kKindType2 = 0x2;  // ramka z payloadem
constexpr uint8_t kKindType4 = 0x4;  // tylko nagłówek (8 B)
constexpr uint8_t kKindTypeF = 0xF;  // tylko nagłówek (8 B)

// Serie śmieci wychodzą w kawałkach po najwyżej kJunkChunk bajtów (patrz Event::junk_cont,
// Event::junk_more), więc parser nie potrzebuje bufora na całą serię. Granice kawałków
// są liczone od początku serii i nie zależą od pocięcia wejścia. Nadpisanie:
// -DATMOSFRAME_JUNK_CHUNK=N.
#ifndef ATMOSFRAME_JUNK_CHUNK
#define ATMOSFRAME_JUNK_CHUNK 64
#endif
static_assert(ATMOSFRAME_JUNK_CHUNK >= 1 && ATMOSFRAME_JUNK_CHUNK <= 65535,
              "ATMOSFRAME_JUNK_CHUNK poza zakresem 1..65535");
constexpr size_t kJunkChunk = ATMOSFRAME_JUNK_CHUNK;

enum class Status : uint8_t {
  Ok,          // kompletna ramka z dobrymi sumami
  HeaderCrc,   // zły CRC-8 nagłówka (liczy się do crc_failures w wyroczni)
  PayloadCrc,  // zły CRC-16 payloadu (j.w.)
  Kind,        // dobry CRC nagłówka, ale nieznany rodzaj ramki (nie jest błędem CRC)
  Junk,        // bajty między ramkami (seria bez EE BB); w parse_frame: to nie jest ramka
};

// "ok", "header_crc", "payload_crc", "kind", "junk".
const char* status_name(Status s);
bool status_from_name(const char* name, size_t len, Status* out);

struct Frame {
  uint8_t sequence = 0;  // starszy półbajt bajtu typ/sekwencja
  uint8_t kind = 0;      // młodszy półbajt: 1, 2, 4 albo 0xF
  uint32_t address = 0;  // 24 bity, big-endian
  const uint8_t* payload = nullptr;  // wskazuje w bufor wejściowy/parsera; nullptr dla 4 i F
  size_t payload_len = 0;
};

// CRC-8 nagłówka: wielomian 0x2F, init 0xFF, bez odbicia; liczony po 5 bajtach
// header[2..6] (typ/sekwencja, adres, długość).
uint8_t crc8_header(const uint8_t* data, size_t n);
// CRC-16/XMODEM (wielomian 0x1021, init 0), jak binascii.crc_hqx(payload, 0).
uint16_t crc16_payload(const uint8_t* data, size_t n);

// Rozmiar ramki wynikający z nagłówka (co najmniej 8 bajtów) albo 0, gdy nagłówek jest zły.
// *status (opcjonalnie) dostaje Ok, Junk (brak EE BB), HeaderCrc albo Kind.
size_t frame_size_from_header(const uint8_t* header, Status* status);

// Sprawdza kompletną ramkę `raw` (n bajtów, dokładnie jedna ramka): Ok i wypełnia *out
// (może być nullptr) albo HeaderCrc/Kind/PayloadCrc. Junk = to nie jest ramka (n < 8,
// brak EE BB albo n różne od rozmiaru z nagłówka). Kolejność jak w py-atmos-serial:
// długość, sync, CRC nagłówka, rodzaj, rozmiar, CRC payloadu.
Status parse_frame(const uint8_t* raw, size_t n, Frame* out);

// Składa ramkę do `out` (pojemność cap). Zwraca długość albo 0, gdy argumenty są poza
// zakresem (sequence > 15, address > 0xFFFFFF, rodzaj inny niż 1/2/4/F, payload pusty dla
// 1/2, dłuższy niż 256 albo niepusty dla 4/F) lub ramka nie mieści się w cap.
size_t build_frame(uint8_t* out, size_t cap, uint8_t sequence, uint8_t kind, uint32_t address,
                   const uint8_t* payload, size_t payload_len);

// Zdarzenie parsera: kompletna ramka albo błąd. Wskaźniki ważne tylko w callbacku.
struct Event {
  Status status = Status::Ok;
  uint32_t t_ms = 0;          // czas przekazany do feed()/flush(), który wywołał zdarzenie
  const uint8_t* raw = nullptr;
  size_t raw_len = 0;         // ile bajtów jest pod `raw`
  // Ok: rozmiar ramki. HeaderCrc/Kind: 8 (nagłówek). PayloadCrc: rozmiar ramki.
  // Junk: bajty tego kawałka. Błąd odrzuca zawsze jeden bajt (EE), reszta jest czytana ponownie.
  size_t total_len = 0;
  // Tylko Junk: seria = kolejne zdarzenia Junk od junk_cont == false do junk_more == false.
  bool junk_cont = false;     // ten kawałek kontynuuje serię (poprzedni miał junk_more)
  bool junk_more = false;     // po tym kawałku seria trwa (będzie kolejny kawałek)
  Frame frame;                // tylko dla status == Ok
};

struct Stats {
  uint32_t frames_ok = 0;
  uint32_t err_header_crc = 0;
  uint32_t err_payload_crc = 0;
  uint32_t err_kind = 0;
  uint32_t err_junk = 0;    // liczba serii śmieci (seria = 1 błąd, niezależnie od liczby kawałków)
  uint64_t bytes_in = 0;
  uint64_t bytes_junk = 0;  // bajty w seriach śmieci
  // Suma odrzuconych bajtów = discarded_bytes z FrameParser: śmieci + po 1 bajcie na każdy
  // błąd HeaderCrc/Kind/PayloadCrc. Końcowe EE czekające na BB nie jest odrzucone.
  uint64_t discarded = 0;
  // crc_failures z py-atmos-serial.
  uint32_t crc_failures() const { return err_header_crc + err_payload_crc; }
  uint32_t errors() const { return err_header_crc + err_payload_crc + err_kind + err_junk; }
};

using EventHandler = void (*)(void* ctx, const Event& ev);

// Parser strumieniowy. Dowolna fragmentacja wejścia daje te same zdarzenia.
//
// Synchronizacja (jak FrameParser z py-atmos-serial): szuka EE BB; zły CRC nagłówka,
// zły rodzaj albo zły CRC payloadu = zdarzenie błędu, odrzucenie JEDNEGO bajtu (EE)
// i szukanie następnego EE BB, więc ramka ukryta w uszkodzonej odzyskuje się. Bajty przed
// EE BB to seria "junk" (w kawałkach po kJunkChunk, ostatni przy następnym EE BB albo
// flush()). Końcowe pojedyncze EE zostaje w buforze (może być początkiem sync).
// Niedokończona ramka na końcu danych czeka na dalsze bajty (bez timeoutu; wywołujący
// może zrobić reset()); odpowiada truncated_tail z Pythona (pending(), pending_data()).
//
// Różnica względem Pythona: bufor ma kMaxFrameSize bajtów, nie 8192; w Pythonie nadmiar
// ponad limit bufora jest odrzucany z przodu, tu nigdy nie dochodzi do nadmiaru.
//
// Callback nie może wywoływać feed()/flush()/reset() tego samego parsera.
class Parser {
 public:
  Parser(EventHandler handler, void* ctx) : handler_(handler), ctx_(ctx) {}

  void feed(const uint8_t* data, size_t len, uint32_t t_ms = 0);
  // Wypycha oczekującą serię śmieci (koniec strumienia/pliku). Nie rusza bufora ramki.
  void flush(uint32_t t_ms = 0);
  // Czyści bufor i niewypchnięty kawałek śmieci, liczniki zostają. Jeśli ostatnie
  // zdarzenie Junk miało junk_more, to ta seria już się nie dokończy.
  void reset();

  const Stats& stats() const { return stats_; }
  void clear_stats() { stats_ = Stats(); }
  size_t pending() const { return n_; }  // bajty niedokończonej ramki w buforze
  const uint8_t* pending_data() const { return buf_; }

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

}  // namespace atmosframe

#endif

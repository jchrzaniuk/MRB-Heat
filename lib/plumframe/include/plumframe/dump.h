// Zrzut tekstowy ramek: jedna linia na zdarzenie, "t_ms status hex".
//
//   12034 ok 68110045560530... (cała ramka, małe litery hex, bez spacji)
//   12290 crc 68...            (cała ramka ze złą sumą)
//   12291 junk 0a0b...         (śmieci: jeden kawałek serii, najwyżej kJunkChunk bajtów)
//
// Seria śmieci dłuższa niż kJunkChunk to kilka kolejnych linii `junk` (patrz
// Event::junk_cont/junk_more); dwie serie nigdy nie sąsiadują ze sobą bez linii
// innego statusu, więc kolejne linie `junk` należą do jednej serii.
//
// Pusta linia i linia od '#' to komentarz (czytnik pomija). Wyjątek: linia
// `#TRUNCATED` (kDumpTruncatedMarker) kończy zrzut obcięty limitem rozmiaru
// (DumpBudget); dump_parse_line zwraca dla niej DumpParse::Truncated.
#ifndef PLUMFRAME_DUMP_H
#define PLUMFRAME_DUMP_H

#include <cstddef>
#include <cstdint>

#include "plumframe/frame.h"

namespace plumframe {

// Najdłuższa możliwa linia (z '\0'): t_ms (10 cyfr) + status + hex najdłuższej ramki.
constexpr size_t kDumpMaxLine = 10 + 1 + 4 + 1 + 2 * kMaxFrameSize + 1;

// Formatuje linię (bez '\n') do out; zwraca długość bez '\0' albo 0 gdy cap za mały.
size_t dump_format_line(char* out, size_t cap, uint32_t t_ms, Status status,
                        const uint8_t* raw, size_t raw_len);
size_t dump_format_event(char* out, size_t cap, const Event& ev);

struct DumpRecord {
  uint32_t t_ms = 0;
  Status status = Status::Ok;
  size_t raw_len = 0;  // bajtów zapisanych do bufora
};

enum class DumpParse : uint8_t {
  Record,     // *rec wypełniony, bajty w buf
  Skip,       // pusta linia lub komentarz
  Error,      // linia niepoprawna (zły format, hex, za długa dla bufora)
  Truncated,  // znacznik #TRUNCATED: zrzut obcięty limitem, dalej nic nie ma
};

// Znacznik końca zrzutu obciętego limitem rozmiaru (bez '\n'). Czytnik, który
// go nie zna, traktuje go jak zwykły komentarz.
extern const char kDumpTruncatedMarker[];
constexpr size_t kDumpTruncatedMarkerLen = 10;  // strlen("#TRUNCATED")

// Limit rozmiaru zrzutu w bajtach wyjścia (z '\n' po każdej linii, łącznie ze
// znacznikiem). Użycie: dla każdej linii zapytaj admit(strlen(linia)); gdy false,
// przerwij zapis i na końcu (jeśli truncated()) dopisz znacznik + '\n'.
// limit == 0 oznacza brak limitu. Limit mniejszy niż znacznik z '\n' jest podnoszony
// do tej wartości (znacznik zawsze się mieści). Po pierwszej odrzuconej linii
// odrzucane są wszystkie następne, więc zrzut jest zawsze prefiksem zdarzeń.
class DumpBudget {
 public:
  explicit DumpBudget(size_t limit = 0)
      : limit_(limit != 0 && limit < kDumpTruncatedMarkerLen + 1 ? kDumpTruncatedMarkerLen + 1 : limit) {}
  bool admit(size_t line_len) {
    if (truncated_) return false;
    const size_t need = line_len + 1;
    if (limit_ != 0 && used_ + need + kDumpTruncatedMarkerLen + 1 > limit_) {
      truncated_ = true;
      return false;
    }
    used_ += need;
    return true;
  }
  bool truncated() const { return truncated_; }
  size_t used() const { return used_; }  // bajty zaakceptowanych linii (bez znacznika)
 private:
  size_t limit_;
  size_t used_ = 0;
  bool truncated_ = false;
};

// Czyta jedną linię (bez '\n'; końcowe '\r' i spacje są ignorowane).
DumpParse dump_parse_line(const char* line, size_t len, DumpRecord* rec,
                          uint8_t* buf, size_t cap);

}  // namespace plumframe

#endif

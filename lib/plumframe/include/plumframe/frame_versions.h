// Tabela wersji ramek (FrameVersionsStructure z PyPlumIO 0.7.11,
// structures/frame_versions.py): bajt N, potem N razy (typ ramki u8, wersja u16 LE).
// Wspólna dla SensorData i RegulatorData.
#ifndef PLUMFRAME_FRAME_VERSIONS_H
#define PLUMFRAME_FRAME_VERSIONS_H

#include <cstddef>
#include <cstdint>

#include "plumframe/bytes.h"

namespace plumframe {

constexpr size_t kMaxFrameVersions = 32;  // różne typy ramek w frame_versions

struct FrameVersionEntry {
  uint8_t frame_type = 0;
  uint16_t version = 0;
};

// Czyta tablicę z r. Zwraca true, gdy przeczytano ją w całości. Przy braku bajtów
// zwraca false i zeruje *count i *dropped (PyPlumIO tworzy słownik „wszystko albo
// nic”). Duplikat typu nadpisuje wcześniejszy wpis; wpisy ponad kMaxFrameVersions
// liczą się w *dropped (nasycenie na 255). `entries` ma kMaxFrameVersions miejsc.
bool decode_frame_versions(Reader& r, uint8_t* count, uint8_t* dropped, FrameVersionEntry* entries);

}  // namespace plumframe

#endif

// Dekoder odpowiedzi ProgramVersion (typ 192), wg PyPlumIO 0.7.11
// pyplumio/structures/program_version.py: struct "<2sB2s3s3HB" (15 bajtów).
#ifndef PLUMFRAME_PROGRAM_VERSION_H
#define PLUMFRAME_PROGRAM_VERSION_H

#include <cstddef>
#include <cstdint>

namespace plumframe {

constexpr size_t kProgramVersionSize = 15;

struct ProgramVersion {
  bool present = false;  // false = payload krótszy niż 15 bajtów (PyPlumIO: błąd dekodowania)
  uint8_t struct_tag[2] = {};
  uint8_t struct_version = 0;
  uint8_t device_id[2] = {};
  uint8_t processor_signature[3] = {};
  uint16_t software[3] = {};  // major.minor.patch oprogramowania (3 x uint16 LE)
  uint8_t last_byte = 0;      // PyPlumIO odrzuca ten bajt (komentarz "recipient")
};

// Zwraca true, gdy zdekodowano (payload >= 15 bajtów; nadmiar ignorowany).
bool decode_program_version(const uint8_t* payload, size_t len, ProgramVersion* out);

}  // namespace plumframe

#endif

#include "plumframe/program_version.h"

#include "plumframe/bytes.h"

namespace plumframe {

bool decode_program_version(const uint8_t* payload, size_t len, ProgramVersion* out) {
  *out = ProgramVersion();
  if (len < kProgramVersionSize) return false;
  out->struct_tag[0] = payload[0];
  out->struct_tag[1] = payload[1];
  out->struct_version = payload[2];
  out->device_id[0] = payload[3];
  out->device_id[1] = payload[4];
  out->processor_signature[0] = payload[5];
  out->processor_signature[1] = payload[6];
  out->processor_signature[2] = payload[7];
  out->software[0] = load_u16le(payload + 8);
  out->software[1] = load_u16le(payload + 10);
  out->software[2] = load_u16le(payload + 12);
  out->last_byte = payload[14];
  out->present = true;
  return true;
}

}  // namespace plumframe

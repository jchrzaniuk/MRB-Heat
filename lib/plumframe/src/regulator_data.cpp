#include "plumframe/regulator_data.h"

#include <cstring>

#include "plumframe/bytes.h"

namespace plumframe {

namespace {

// Rozmiar stały typu albo 0 dla typów o rozmiarze zmiennym/zerowym.
size_t fixed_size(uint8_t type) {
  switch (type) {
    case kTypeSignedChar:
    case kTypeUnsignedChar: return 1;
    case kTypeShort:
    case kTypeUnsignedShort: return 2;
    case kTypeInt:
    case kTypeUnsignedInt:
    case kTypeFloat:
    case kTypeIPv4: return 4;
    case kTypeDouble:
    case kTypeInt64:
    case kTypeUInt64: return 8;
    case kTypeIPv6: return 16;
    default: return 0;
  }
}

uint64_t load_u64le(const uint8_t* p) {
  return static_cast<uint64_t>(load_u32le(p)) | (static_cast<uint64_t>(load_u32le(p + 4)) << 32);
}

}  // namespace

bool decode_regulator_data(const uint8_t* payload, size_t len, const RegulatorDataSchema* schema,
                           RegulatorData* out) {
  out->reset();
  if (len < 4) return false;  // PyPlumIO: IndexError przy czytaniu wersji
  out->version_present = true;
  out->version_minor = payload[2];
  out->version_major = payload[3];
  out->version_supported = out->version_major == 1 && out->version_minor == 0;
  if (!out->version_supported) {
    out->complete = true;  // PyPlumIO: ramka poprawna, brak danych
    return true;
  }
  Reader r(payload, len);
  r.skip(4);
  if (!decode_frame_versions(r, &out->frame_versions_count, &out->frame_versions_dropped,
                            out->frame_versions))
    return false;
  out->frame_versions_present = true;
  if (schema == nullptr || schema->count == 0) {
    out->schema_missing = true;
    out->complete = true;
    return true;
  }

  out->values_present = true;
  const size_t count = schema->count < kMaxSchemaEntries ? schema->count : kMaxSchemaEntries;
  size_t off = r.offset();  // może przekroczyć len (String bez zera), jak w PyPlumIO
  unsigned bit = 0;         // następny bit w BitArray
  for (size_t i = 0; i < count; ++i) {
    const SchemaEntry& e = schema->entries[i];
    RegValue& v = out->values[i];
    v = RegValue();
    v.type = e.type;
    v.param_id = e.param_id;
    const bool is_bit = e.type == kTypeBitArray;
    if (!is_bit && bit > 0) {  // bajt po niepełnej serii bitów
      off += 1;
      bit = 0;
    }
    const size_t avail = off <= len ? len - off : 0;
    const size_t size = fixed_size(e.type);
    const uint8_t* p = payload + (off <= len ? off : len);
    switch (e.type) {
      case kTypeUndefined:
      case kTypeUndefined2:
        break;  // None, rozmiar 0
      case kTypeBitArray:
        if (avail < 1) return false;
        v.kind = RegValueKind::Bool;
        v.b = ((p[0] >> bit) & 1u) != 0;
        if (bit == 7) {
          bit = 0;
          off += 1;
        } else {
          ++bit;
        }
        break;
      case kTypeString:
      case kTypeString2: {
        // Rozmiar = długość do zera + 1; bez zera: reszta danych + 1 (jak PyPlumIO).
        size_t n = 0;
        while (n < avail && p[n] != 0) ++n;
        v.kind = RegValueKind::Unhandled;
        off += n + 1;
        break;
      }
      case kTypeIPv4:
      case kTypeIPv6:
        if (avail < size) return false;
        v.kind = RegValueKind::Unhandled;
        off += size;
        break;
      default:  // typy liczbowe
        if (avail < size) return false;
        switch (e.type) {
          case kTypeSignedChar: v.kind = RegValueKind::Signed; v.i = static_cast<int8_t>(p[0]); break;
          case kTypeUnsignedChar: v.kind = RegValueKind::Unsigned; v.u = p[0]; break;
          case kTypeShort: v.kind = RegValueKind::Signed; v.i = static_cast<int16_t>(load_u16le(p)); break;
          case kTypeUnsignedShort: v.kind = RegValueKind::Unsigned; v.u = load_u16le(p); break;
          case kTypeInt: v.kind = RegValueKind::Signed; v.i = static_cast<int32_t>(load_u32le(p)); break;
          case kTypeUnsignedInt: v.kind = RegValueKind::Unsigned; v.u = load_u32le(p); break;
          case kTypeFloat: v.kind = RegValueKind::Float; v.f = load_f32le(p); break;
          case kTypeDouble: {
            const uint64_t u = load_u64le(p);
            double d;
            static_assert(sizeof d == sizeof u, "double musi mieć 64 bity");
            std::memcpy(&d, &u, sizeof d);
            v.kind = RegValueKind::Float;
            v.f = d;
            break;
          }
          case kTypeInt64: v.kind = RegValueKind::Signed; v.i = static_cast<int64_t>(load_u64le(p)); break;
          default: v.kind = RegValueKind::Unsigned; v.u = load_u64le(p); break;  // UInt64
        }
        off += size;
        break;
    }
    out->values_count = static_cast<uint16_t>(i + 1);
  }
  out->complete = true;
  return true;
}

}  // namespace plumframe

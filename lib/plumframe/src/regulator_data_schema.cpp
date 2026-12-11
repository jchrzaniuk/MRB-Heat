#include "plumframe/regulator_data_schema.h"

#include "plumframe/bytes.h"

namespace plumframe {

namespace {
// Kolejność jak DATA_TYPES w pyplumio/data_types.py.
const char* const kTypeNames[kDataTypeCount] = {
    "Undefined", "SignedChar", "Short",  "Int",    "UnsignedChar", "UnsignedShort",
    "UnsignedInt", "Float",    "Undefined", "Double", "BitArray",   "String",
    "String",    "Int64",      "UInt64", "IPv4",   "IPv6"};
}  // namespace

const char* data_type_name(uint8_t type) { return type < kDataTypeCount ? kTypeNames[type] : nullptr; }

const char* schema_status_name(SchemaStatus s) {
  switch (s) {
    case SchemaStatus::Ok: return "ok";
    case SchemaStatus::Truncated: return "truncated";
    case SchemaStatus::Overflow: return "overflow";
    case SchemaStatus::BadType: return "bad_type";
  }
  return "?";
}

SchemaStatus decode_regulator_data_schema(const uint8_t* payload, size_t len, RegulatorDataSchema* out) {
  out->clear();
  if (len < 2) return SchemaStatus::Truncated;
  const size_t n = load_u16le(payload);
  out->declared = static_cast<uint16_t>(n);
  if (n == 0) return SchemaStatus::Ok;
  if (len - 2 < n * 3) return SchemaStatus::Truncated;
  if (n > kMaxSchemaEntries) return SchemaStatus::Overflow;
  for (size_t i = 0; i < n; ++i) {
    const uint8_t* b = payload + 2 + 3 * i;
    if (b[0] >= kDataTypeCount) return SchemaStatus::BadType;
  }
  for (size_t i = 0; i < n; ++i) {
    const uint8_t* b = payload + 2 + 3 * i;
    out->entries[i].type = b[0];
    out->entries[i].param_id = load_u16le(b + 1);
  }
  out->count = static_cast<uint16_t>(n);
  return SchemaStatus::Ok;
}

SchemaStatus update_regulator_data_schema(RegulatorDataSchema* current, const uint8_t* payload, size_t len) {
  RegulatorDataSchema tmp;
  const SchemaStatus st = decode_regulator_data_schema(payload, len, &tmp);
  if (st == SchemaStatus::Ok && tmp.count > 0) *current = tmp;
  return st;
}

}  // namespace plumframe

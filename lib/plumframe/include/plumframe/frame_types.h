// Nazwy typów ramek Plum (FrameType z PyPlumIO 0.7.11, pyplumio/const.py).
#ifndef PLUMFRAME_FRAME_TYPES_H
#define PLUMFRAME_FRAME_TYPES_H

#include <cstddef>
#include <cstdint>

namespace plumframe {

// Typy używane przez dekodery tej biblioteki.
constexpr uint8_t kFrameTypeSensorData = 53;       // MESSAGE_SENSOR_DATA
constexpr uint8_t kFrameTypeRegulatorData = 8;     // MESSAGE_REGULATOR_DATA
constexpr uint8_t kFrameTypeRegulatorDataSchemaRequest = 85;     // REQUEST_REGULATOR_DATA_SCHEMA
constexpr uint8_t kFrameTypeRegulatorDataSchemaResponse = 213;   // RESPONSE_REGULATOR_DATA_SCHEMA
constexpr uint8_t kFrameTypeProgramVersionRequest = 64;    // REQUEST_PROGRAM_VERSION
constexpr uint8_t kFrameTypeProgramVersionResponse = 192;  // RESPONSE_PROGRAM_VERSION

struct FrameTypeName {
  uint8_t type;
  const char* name;  // dokładnie nazwa członka FrameType, np. "MESSAGE_SENSOR_DATA"
};

// Tablica posortowana rosnąco po `type`.
const FrameTypeName* frame_type_table(size_t* count);

// Nazwa albo nullptr dla typu nieznanego PyPlumIO.
const char* frame_type_name(uint8_t type);

}  // namespace plumframe

#endif

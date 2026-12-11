#include "plumframe/frame_types.h"

namespace plumframe {

namespace {
// Źródło: PyPlumIO (https://github.com/denpamusic/PyPlumIO) pyplumio/const.py, class FrameType (0.7.11).
const FrameTypeName kTable[] = {
    {8, "MESSAGE_REGULATOR_DATA"},
    {24, "REQUEST_STOP_MASTER"},
    {25, "REQUEST_START_MASTER"},
    {48, "REQUEST_CHECK_DEVICE"},
    {49, "REQUEST_ECOMAX_PARAMETERS"},
    {50, "REQUEST_MIXER_PARAMETERS"},
    {51, "REQUEST_SET_ECOMAX_PARAMETER"},
    {52, "REQUEST_SET_MIXER_PARAMETER"},
    {53, "MESSAGE_SENSOR_DATA"},
    {54, "REQUEST_SCHEDULES"},
    {55, "REQUEST_SET_SCHEDULE"},
    {56, "REQUEST_ECOMAX_PARAMETER_CHANGES"},
    {57, "REQUEST_UID"},
    {58, "REQUEST_PASSWORD"},
    {59, "REQUEST_ECOMAX_CONTROL"},
    {61, "REQUEST_ALERTS"},
    {64, "REQUEST_PROGRAM_VERSION"},
    {85, "REQUEST_REGULATOR_DATA_SCHEMA"},
    {92, "REQUEST_THERMOSTAT_PARAMETERS"},
    {93, "REQUEST_SET_THERMOSTAT_PARAMETER"},
    {97, "REQUEST_ECOMAX_SERVICE_PARAMETERS"},
    {112, "REQUEST_SET_ECOMAX_SERVICE_PARAMETER"},
    {176, "RESPONSE_DEVICE_AVAILABLE"},
    {177, "RESPONSE_ECOMAX_PARAMETERS"},
    {178, "RESPONSE_MIXER_PARAMETERS"},
    {179, "RESPONSE_SET_ECOMAX_PARAMETER"},
    {180, "RESPONSE_SET_MIXER_PARAMETER"},
    {182, "RESPONSE_SCHEDULES"},
    {185, "RESPONSE_UID"},
    {186, "RESPONSE_PASSWORD"},
    {187, "RESPONSE_ECOMAX_CONTROL"},
    {189, "RESPONSE_ALERTS"},
    {192, "RESPONSE_PROGRAM_VERSION"},
    {212, "RESPONSE_ECOMAX_PARAMETER_CHANGES"},
    {213, "RESPONSE_REGULATOR_DATA_SCHEMA"},
    {220, "RESPONSE_THERMOSTAT_PARAMETERS"},
    {221, "RESPONSE_SET_THERMOSTAT_PARAMETER"},
    {225, "RESPONSE_ECOMAX_SERVICE_PARAMETERS"},
    {240, "RESPONSE_SET_ECOMAX_SERVICE_PARAMETER"},
};
constexpr size_t kCount = sizeof(kTable) / sizeof(kTable[0]);
}  // namespace

const FrameTypeName* frame_type_table(size_t* count) {
  if (count != nullptr) *count = kCount;
  return kTable;
}

const char* frame_type_name(uint8_t type) {
  size_t lo = 0, hi = kCount;
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (kTable[mid].type == type) return kTable[mid].name;
    if (kTable[mid].type < type) lo = mid + 1; else hi = mid;
  }
  return nullptr;
}

}  // namespace plumframe

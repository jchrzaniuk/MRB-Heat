#include "plumframe/frame_versions.h"

namespace plumframe {

bool decode_frame_versions(Reader& r, uint8_t* count, uint8_t* dropped, FrameVersionEntry* entries) {
  *count = 0;
  *dropped = 0;
  uint8_t n;
  if (!r.u8(&n)) return false;
  for (uint8_t i = 0; i < n; ++i) {
    uint8_t type;
    uint16_t ver;
    if (!r.u8(&type) || !r.u16(&ver)) {
      *count = 0;
      *dropped = 0;
      return false;
    }
    bool found = false;
    for (uint8_t k = 0; k < *count; ++k) {
      if (entries[k].frame_type == type) {
        entries[k].version = ver;
        found = true;
        break;
      }
    }
    if (found) continue;
    if (*count < kMaxFrameVersions) {
      entries[*count].frame_type = type;
      entries[*count].version = ver;
      ++*count;
    } else if (*dropped < 255) {
      ++*dropped;
    }
  }
  return true;
}

}  // namespace plumframe

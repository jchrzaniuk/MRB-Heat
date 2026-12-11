// Odczyt liczb z bajtów (little-endian), bez rzutowań wskaźników.
#ifndef PLUMFRAME_BYTES_H
#define PLUMFRAME_BYTES_H

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace plumframe {

inline uint16_t load_u16le(const uint8_t* p) {
  return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}
inline uint32_t load_u32le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
// IEEE 754 binary32 little-endian (struct "<f" w Pythonie).
inline float load_f32le(const uint8_t* p) {
  static_assert(sizeof(float) == sizeof(uint32_t), "float musi mieć 32 bity");
  const uint32_t u = load_u32le(p);
  float f;
  std::memcpy(&f, &u, sizeof f);
  return f;
}

// Czytnik z kontrolą granic: każdy odczyt poza danymi zwraca false i nic nie zmienia.
class Reader {
 public:
  Reader(const uint8_t* data, size_t len) : p_(data), n_(len) {}
  size_t offset() const { return off_; }
  void skip(size_t k) { off_ += k; }  // bez kontroli, jak `offset += n` w PyPlumIO
  bool u8(uint8_t* v) {
    if (off_ >= n_) return false;
    *v = p_[off_++];
    return true;
  }
  bool peek_u8(size_t ahead, uint8_t* v) const {  // bajt w off_+ahead, bez przesuwania
    if (off_ > n_ || ahead >= n_ - off_) return false;
    *v = p_[off_ + ahead];
    return true;
  }
  bool u16(uint16_t* v) {
    if (!has(2)) return false;
    *v = load_u16le(p_ + off_);
    off_ += 2;
    return true;
  }
  bool u32(uint32_t* v) {
    if (!has(4)) return false;
    *v = load_u32le(p_ + off_);
    off_ += 4;
    return true;
  }
  bool f32(float* v) {
    if (!has(4)) return false;
    *v = load_f32le(p_ + off_);
    off_ += 4;
    return true;
  }

 private:
  bool has(size_t k) const { return off_ <= n_ && n_ - off_ >= k; }
  const uint8_t* p_;
  size_t n_;
  size_t off_ = 0;
};

}  // namespace plumframe

#endif

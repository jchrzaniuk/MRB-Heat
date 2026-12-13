#include "atmosframe/frame.h"

#include <cstring>

namespace atmosframe {

const char* status_name(Status s) {
  switch (s) {
    case Status::Ok: return "ok";
    case Status::HeaderCrc: return "header_crc";
    case Status::PayloadCrc: return "payload_crc";
    case Status::Kind: return "kind";
    case Status::Junk: return "junk";
  }
  return "?";
}

bool status_from_name(const char* name, size_t len, Status* out) {
  static const Status all[] = {Status::Ok, Status::HeaderCrc, Status::PayloadCrc, Status::Kind,
                               Status::Junk};
  for (Status s : all) {
    const char* n = status_name(s);
    if (std::strlen(n) == len && std::memcmp(n, name, len) == 0) {
      *out = s;
      return true;
    }
  }
  return false;
}

uint8_t crc8_header(const uint8_t* data, size_t n) {
  uint8_t crc = 0xFF;
  for (size_t i = 0; i < n; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) crc = static_cast<uint8_t>((crc << 1) ^ ((crc & 0x80) ? 0x2F : 0));
  }
  return crc;
}

uint16_t crc16_payload(const uint8_t* data, size_t n) {
  uint16_t crc = 0;
  for (size_t i = 0; i < n; ++i) {
    crc ^= static_cast<uint16_t>(data[i] << 8);
    for (int b = 0; b < 8; ++b)
      crc = static_cast<uint16_t>((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
  }
  return crc;
}

static bool kind_has_payload(uint8_t kind) { return kind == kKindType1 || kind == kKindType2; }
static bool kind_header_only(uint8_t kind) { return kind == kKindType4 || kind == kKindTypeF; }

size_t frame_size_from_header(const uint8_t* h, Status* status) {
  Status st = Status::Ok;
  size_t size = 0;
  if (h[0] != kSync0 || h[1] != kSync1) {
    st = Status::Junk;
  } else if (crc8_header(h + 2, 5) != h[7]) {
    st = Status::HeaderCrc;
  } else {
    const uint8_t kind = h[2] & 0x0F;
    if (kind_has_payload(kind)) size = kHeaderSize + static_cast<size_t>(h[6]) + 1 + 2;
    else if (kind_header_only(kind)) size = kHeaderSize;
    else st = Status::Kind;
  }
  if (status != nullptr) *status = st;
  return size;
}

Status parse_frame(const uint8_t* raw, size_t n, Frame* out) {
  if (n < kHeaderSize) return Status::Junk;
  Status st;
  const size_t size = frame_size_from_header(raw, &st);
  if (size == 0) return st;
  if (n != size) return Status::Junk;
  const uint8_t kind = raw[2] & 0x0F;
  const size_t plen = size > kHeaderSize ? size - kHeaderSize - 2 : 0;
  if (plen > 0) {
    const uint16_t want = static_cast<uint16_t>((raw[size - 2] << 8) | raw[size - 1]);
    if (crc16_payload(raw + kHeaderSize, plen) != want) return Status::PayloadCrc;
  }
  if (out != nullptr) {
    out->sequence = static_cast<uint8_t>(raw[2] >> 4);
    out->kind = kind;
    out->address = (static_cast<uint32_t>(raw[3]) << 16) | (static_cast<uint32_t>(raw[4]) << 8) | raw[5];
    out->payload = plen > 0 ? raw + kHeaderSize : nullptr;
    out->payload_len = plen;
  }
  return Status::Ok;
}

size_t build_frame(uint8_t* out, size_t cap, uint8_t sequence, uint8_t kind, uint32_t address,
                   const uint8_t* payload, size_t payload_len) {
  if (sequence > 0x0F || address > 0xFFFFFF) return 0;
  size_t size;
  if (kind_header_only(kind)) {
    if (payload_len != 0) return 0;
    size = kHeaderSize;
  } else if (kind_has_payload(kind)) {
    if (payload_len == 0 || payload_len > kMaxPayload) return 0;
    size = kHeaderSize + payload_len + 2;
  } else {
    return 0;
  }
  if (size > cap) return 0;
  out[0] = kSync0;
  out[1] = kSync1;
  out[2] = static_cast<uint8_t>((sequence << 4) | kind);
  out[3] = static_cast<uint8_t>(address >> 16);
  out[4] = static_cast<uint8_t>(address >> 8);
  out[5] = static_cast<uint8_t>(address);
  out[6] = payload_len > 0 ? static_cast<uint8_t>(payload_len - 1) : 0;
  out[7] = crc8_header(out + 2, 5);
  if (payload_len > 0) {
    std::memcpy(out + kHeaderSize, payload, payload_len);
    const uint16_t c = crc16_payload(payload, payload_len);
    out[size - 2] = static_cast<uint8_t>(c >> 8);
    out[size - 1] = static_cast<uint8_t>(c);
  }
  return size;
}

void Parser::reset() {
  n_ = 0;
  junk_len_ = 0;
  junk_cont_ = false;
}

void Parser::emit(Status st, uint32_t t_ms, const uint8_t* raw, size_t raw_len, size_t total) {
  Event ev;
  ev.status = st;
  ev.t_ms = t_ms;
  ev.raw = raw;
  ev.raw_len = raw_len;
  ev.total_len = total;
  switch (st) {
    case Status::Ok:
      parse_frame(raw, raw_len, &ev.frame);
      ++stats_.frames_ok;
      break;
    case Status::HeaderCrc: ++stats_.err_header_crc; ++stats_.discarded; break;
    case Status::PayloadCrc: ++stats_.err_payload_crc; ++stats_.discarded; break;
    case Status::Kind: ++stats_.err_kind; ++stats_.discarded; break;
    case Status::Junk: break;  // liczy junk_emit (1 seria = 1 błąd)
  }
  if (handler_ != nullptr) handler_(ctx_, ev);
}

void Parser::junk_emit(uint32_t t_ms, bool more) {
  Event ev;
  ev.status = Status::Junk;
  ev.t_ms = t_ms;
  ev.raw = junk_buf_;
  ev.raw_len = junk_len_;
  ev.total_len = junk_len_;
  ev.junk_cont = junk_cont_;
  ev.junk_more = more;
  if (!junk_cont_) ++stats_.err_junk;
  junk_len_ = 0;
  junk_cont_ = more;
  if (handler_ != nullptr) handler_(ctx_, ev);  // junk_buf_ zostaje nietknięty do końca callbacku
}

void Parser::junk_add(const uint8_t* p, size_t n, uint32_t t_ms) {
  stats_.bytes_junk += n;
  stats_.discarded += n;
  while (n > 0) {
    // Pełny kawałek wychodzi dopiero, gdy jest kolejny bajt serii, więc ostatni kawałek nie jest pusty.
    if (junk_len_ == kJunkChunk) junk_emit(t_ms, true);
    size_t take = kJunkChunk - junk_len_;
    if (take > n) take = n;
    std::memcpy(junk_buf_ + junk_len_, p, take);
    junk_len_ += take;
    p += take;
    n -= take;
  }
}

void Parser::junk_flush(uint32_t t_ms) {
  if (junk_len_ == 0) return;
  junk_emit(t_ms, false);
}

void Parser::flush(uint32_t t_ms) { junk_flush(t_ms); }

void Parser::feed(const uint8_t* data, size_t len, uint32_t t_ms) {
  stats_.bytes_in += len;
  while (len > 0) {
    // Po process() w buforze jest mniej niż kMaxFrameSize bajtów (kompletna ramka
    // mieści się w buforze i zostaje skonsumowana), więc `room` > 0.
    const size_t room = kMaxFrameSize - n_;
    const size_t take = len < room ? len : room;
    std::memcpy(buf_ + n_, data, take);
    n_ += take;
    data += take;
    len -= take;
    process(t_ms);
  }
}

void Parser::process(uint32_t t_ms) {
  size_t pos = 0;
  for (;;) {
    // Szukaj EE BB od pos.
    size_t idx = pos;
    bool found = false;
    while (idx < n_) {
      const void* e = std::memchr(buf_ + idx, kSync0, n_ - idx);
      if (e == nullptr) {
        idx = n_;
        break;
      }
      idx = static_cast<size_t>(static_cast<const uint8_t*>(e) - buf_);
      if (idx + 1 < n_ && buf_[idx + 1] == kSync1) {
        found = true;
        break;
      }
      if (idx + 1 >= n_) break;  // końcowe EE: może być początkiem sync
      ++idx;
    }
    if (!found) {
      // Wszystko przed końcowym EE to śmieci; końcowe EE zostaje w buforze.
      const bool trailing_ee = idx < n_ && buf_[idx] == kSync0 && idx + 1 == n_;
      const size_t junk_end = trailing_ee ? idx : n_;
      junk_add(buf_ + pos, junk_end - pos, t_ms);
      pos = junk_end;
      break;
    }
    junk_add(buf_ + pos, idx - pos, t_ms);
    pos = idx;
    junk_flush(t_ms);
    if (n_ - pos < kHeaderSize) break;
    Status st;
    const size_t size = frame_size_from_header(buf_ + pos, &st);
    if (size == 0) {  // HeaderCrc albo Kind (sync już sprawdzony)
      emit(st, t_ms, buf_ + pos, kHeaderSize, kHeaderSize);
      pos += 1;
      continue;
    }
    if (n_ - pos < size) break;
    st = parse_frame(buf_ + pos, size, nullptr);
    if (st == Status::Ok) {
      emit(Status::Ok, t_ms, buf_ + pos, size, size);
      pos += size;
    } else {
      emit(st, t_ms, buf_ + pos, size, size);
      pos += 1;
    }
  }
  if (pos > 0) {
    n_ -= pos;
    if (n_ > 0) std::memmove(buf_, buf_ + pos, n_);
  }
}

}  // namespace atmosframe

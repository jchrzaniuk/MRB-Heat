#include "plumframe/frame.h"

#include <cstring>

namespace plumframe {

const char* status_name(Status s) {
  switch (s) {
    case Status::Ok: return "ok";
    case Status::Crc: return "crc";
    case Status::End: return "end";
    case Status::Len: return "len";
    case Status::Junk: return "junk";
  }
  return "?";
}

bool status_from_name(const char* name, size_t len, Status* out) {
  static const Status all[] = {Status::Ok, Status::Crc, Status::End, Status::Len, Status::Junk};
  for (Status s : all) {
    const char* n = status_name(s);
    if (std::strlen(n) == len && std::memcmp(n, name, len) == 0) {
      *out = s;
      return true;
    }
  }
  return false;
}

uint8_t frame_bcc(const uint8_t* data, size_t n) {
  uint8_t x = 0;
  for (size_t i = 0; i < n; ++i) x ^= data[i];
  return x;
}

Status parse_frame(const uint8_t* raw, size_t n, Frame* out) {
  if (n < kMinFrameSize || n > kMaxFrameSize || raw[0] != kFrameStart) return Status::Len;
  const size_t size = static_cast<size_t>(raw[1]) | (static_cast<size_t>(raw[2]) << 8);
  if (size != n) return Status::Len;
  if (raw[n - 1] != kFrameEnd) return Status::End;
  if (frame_bcc(raw, n - 2) != raw[n - 2]) return Status::Crc;
  if (out != nullptr) {
    out->recipient = raw[3];
    out->sender = raw[4];
    out->sender_type = raw[5];
    out->econet_version = raw[6];
    out->frame_type = raw[7];
    out->payload = raw + kHeaderSize + 1;
    out->payload_len = n - kMinFrameSize;
  }
  return Status::Ok;
}

size_t build_frame(uint8_t* out, size_t cap, uint8_t recipient, uint8_t sender,
                   uint8_t sender_type, uint8_t econet_version, uint8_t frame_type,
                   const uint8_t* payload, size_t payload_len) {
  const size_t size = kMinFrameSize + payload_len;
  if (size > cap || size > 65535) return 0;
  out[0] = kFrameStart;
  out[1] = static_cast<uint8_t>(size & 0xFF);
  out[2] = static_cast<uint8_t>(size >> 8);
  out[3] = recipient;
  out[4] = sender;
  out[5] = sender_type;
  out[6] = econet_version;
  out[7] = frame_type;
  if (payload_len > 0) std::memcpy(out + 8, payload, payload_len);
  out[size - 2] = frame_bcc(out, size - 2);
  out[size - 1] = kFrameEnd;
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
  if (st == Status::Ok) parse_frame(raw, raw_len, &ev.frame);
  switch (st) {
    case Status::Ok: ++stats_.frames_ok; break;
    case Status::Crc: ++stats_.err_crc; break;
    case Status::End: ++stats_.err_end; break;
    case Status::Len: ++stats_.err_len; break;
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
    const size_t avail = n_ - pos;
    const void* hit = avail > 0 ? std::memchr(buf_ + pos, kFrameStart, avail) : nullptr;
    if (hit == nullptr) {
      junk_add(buf_ + pos, avail, t_ms);
      pos = n_;
      break;
    }
    const size_t idx = static_cast<size_t>(static_cast<const uint8_t*>(hit) - buf_);
    junk_add(buf_ + pos, idx - pos, t_ms);
    pos = idx;
    junk_flush(t_ms);
    if (n_ - pos < kHeaderSize) break;
    const size_t size = static_cast<size_t>(buf_[pos + 1]) | (static_cast<size_t>(buf_[pos + 2]) << 8);
    if (size < kMinFrameSize || size > kMaxFrameSize) {
      emit(Status::Len, t_ms, buf_ + pos, 1, 1);
      pos += 1;
      continue;
    }
    if (n_ - pos < size) break;
    const Status st = parse_frame(buf_ + pos, size, nullptr);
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

}  // namespace plumframe

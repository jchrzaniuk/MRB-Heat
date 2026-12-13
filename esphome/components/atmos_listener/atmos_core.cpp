// Licencja: MIT (c) Jakub Chrzaniuk.
#include "atmos_core.h"

namespace atmos_listener {

Core::Core() : parser_(&Core::on_event, this), decoder_(&Core::on_observation, &Core::on_rtc, this) {}

void Core::feed(const uint8_t* data, size_t len, uint32_t now_ms) {
  now_ms_ = now_ms;
  parser_.feed(data, len, now_ms);
}

void Core::on_event(void* ctx, const atmosframe::Event& ev) {
  Core* c = static_cast<Core*>(ctx);
  if (ev.status != atmosframe::Status::Ok) return;
  c->have_frame_ = true;
  c->frame_ms_ = c->now_ms_;
  c->decoder_.feed(ev.frame);
}

void Core::on_observation(void* ctx, const atmosframe::Observation& o) {
  Core* c = static_cast<Core*>(ctx);
  if (o.channel >= kChannels || static_cast<size_t>(o.key) >= atmosframe::kKeyCount) return;
  Slot& s = c->slots_[static_cast<size_t>(o.key)][o.channel];
  s.value = o.value;
  s.flag = o.flag;
  s.t_ms = c->now_ms_;
  s.valid = true;
}

void Core::on_rtc(void* ctx, const atmosframe::Rtc& r) {
  Core* c = static_cast<Core*>(ctx);
  c->rtc_ = r;
  c->have_rtc_ = true;
}

bool Core::get_value(atmosframe::Key key, uint8_t channel, uint32_t now_ms, double* out) const {
  if (channel >= kChannels || static_cast<size_t>(key) >= atmosframe::kKeyCount) return false;
  const Slot& s = slots_[static_cast<size_t>(key)][channel];
  if (!s.valid || !fresh(s.t_ms, now_ms)) return false;
  *out = s.value;
  return true;
}

bool Core::get_flag(atmosframe::Key key, uint8_t channel, uint32_t now_ms, bool* out) const {
  if (channel >= kChannels || static_cast<size_t>(key) >= atmosframe::kKeyCount) return false;
  const Slot& s = slots_[static_cast<size_t>(key)][channel];
  if (!s.valid || !fresh(s.t_ms, now_ms)) return false;
  *out = s.flag;
  return true;
}

bool Core::frame_age_ms(uint32_t now_ms, uint32_t* age) const {
  if (!have_frame_) return false;
  *age = now_ms - frame_ms_;
  return true;
}

bool Core::data_fresh(uint32_t now_ms) const { return have_frame_ && fresh(frame_ms_, now_ms); }

uint32_t Core::diag(Diag d) const {
  const atmosframe::Stats& s = parser_.stats();
  switch (d) {
    case Diag::FramesOk: return s.frames_ok;
    case Diag::ErrHeaderCrc: return s.err_header_crc;
    case Diag::ErrPayloadCrc: return s.err_payload_crc;
    case Diag::ErrKind: return s.err_kind;
    case Diag::ErrJunk: return s.err_junk;
  }
  return 0;
}

}  // namespace atmos_listener

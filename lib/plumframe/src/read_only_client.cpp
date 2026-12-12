// Patrz read_only_client.h. Licencja: MIT (c) Jakub Chrzaniuk.
#include "plumframe/read_only_client.h"

#include <cstring>

#include "plumframe/frame_types.h"

namespace plumframe {

namespace {

constexpr uint8_t kTypeStartMaster = 25;
constexpr uint8_t kTypeCheckDevice = 48;
constexpr uint8_t kTypeSchemaRequest = 85;
constexpr uint8_t kTypeDeviceAvailable = 176;

// Ładunek 176: NetworkInfoStructure.encode(NetworkInfo()) z PyPlumIO (35 B: sieć "pusta",
// Wi-Fi bez szyfrowania, jakość 100). Bajty w tests/poll_fixture.h pochodzą z PyPlumIO i test
// porównuje je z tym, co wsad nadaje.
constexpr uint8_t kDeviceAvailablePayload[] = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x64, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// Ładunek 192: "<2sB2s3s3HB": FF FF, 05, device_id 7A 00, processor_signature 00 00 00,
// wersja programu 3 x u16 LE (kPollProgramVersion = 0.6.0), nadawca 0x56.
constexpr uint8_t kProgramVersionPayload[] = {
    0xFF, 0xFF, 0x05, 0x7A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, kPollSender,
};

// JEDYNE miejsce budowania ramki do nadania. Typ spoza kPollAllowedTypes daje 0 (nic się
// nie buduje), więc żaden inny typ nie opuści tego pliku, niezależnie od wywołującego.
size_t build_tx_frame(uint8_t type, const uint8_t* payload, size_t len, uint8_t* out, size_t cap) {
  if (!poll_type_allowed(type)) return 0;
  return build_frame(out, cap, kPollRecipient, kPollSender, kPollSenderType, kPollEconetVersion, type, payload, len);
}

bool reached(uint32_t now, uint32_t t) { return static_cast<int32_t>(now - t) >= 0; }

}  // namespace

const char* poll_state_name(PollState s) {
  switch (s) {
    case PollState::Passive: return "passive";
    case PollState::Listening: return "listening";
    case PollState::Active: return "active";
    case PollState::BlockedEcoNet: return "blocked_econet";
  }
  return "?";
}

void ReadOnlyClient::start(uint32_t now_ms, uint32_t listen_ms) {
  *this = ReadOnlyClient();
  state_ = PollState::Listening;
  start_ms_ = now_ms;
  listen_ms_ = listen_ms;
}

void ReadOnlyClient::on_rx_bytes(uint32_t now_ms) {
  have_rx_ = true;
  last_rx_ms_ = now_ms;
}

void ReadOnlyClient::block() {
  state_ = PollState::BlockedEcoNet;
  pending_device_ = Pending();
  pending_version_ = Pending();
  echo_expected_ = false;
}

bool ReadOnlyClient::is_echo(const Event& ev) const {
  return echo_expected_ && have_tx_ && ev.raw_len == last_tx_len_ && ev.t_ms - last_tx_ms_ <= kPollEchoWindowMs &&
         std::memcmp(ev.raw, last_tx_, last_tx_len_) == 0;
}

void ReadOnlyClient::on_event(const Event& ev) {
  if (state_ == PollState::Passive || state_ == PollState::BlockedEcoNet) return;
  if (ev.status != Status::Ok) return;
  const Frame& f = ev.frame;

  if (f.sender == kPollSender) {
    if (is_echo(ev)) {
      echo_expected_ = false;  // własne echo, jedno na ramkę
    } else {
      block();             // obcy ecoNET (np. ecoNET300) na magistrali
    }
    return;
  }
  if (f.frame_type == kTypeDeviceAvailable || f.frame_type == kFrameTypeProgramVersionResponse) {
    block();  // ktoś inny odpowiada jako ecoNET
    return;
  }

  if (f.frame_type == kFrameTypeSensorData) {
    if (!have_sd_) next_schema_ms_ = ev.t_ms;
    have_sd_ = true;
    last_sd_ms_ = ev.t_ms;
    sm_attempts_ = 0;
    next_sm_ms_ = ev.t_ms + kPollSensorLossMs;
    return;
  }
  if (f.frame_type == kFrameTypeRegulatorDataSchemaResponse) {
    schema_live_ = true;
    return;
  }

  // Zapytania ecoMAX do nas: tylko od 0x45, tylko do 0x56 (nie broadcast, nie do innych).
  if (f.sender != kPollRecipient || f.recipient != kPollSender) return;
  if (f.frame_type != kTypeCheckDevice && f.frame_type != kFrameTypeProgramVersionRequest) return;
  queried_ = true;
  if (state_ != PollState::Active && !(state_ == PollState::Listening && reached(ev.t_ms, start_ms_ + listen_ms_))) return;
  Pending& p = f.frame_type == kTypeCheckDevice ? pending_device_ : pending_version_;
  p.set = true;
  p.t_ms = ev.t_ms;
  p.seq = ++seq_;
}

uint32_t ReadOnlyClient::tx_count(uint8_t type) const {
  for (size_t i = 0; i < kPollAllowedTypeCount; ++i)
    if (kPollAllowedTypes[i] == type) return tx_by_type_[i];
  return 0;
}

size_t ReadOnlyClient::emit(uint8_t type, const uint8_t* payload, size_t len, uint8_t* out, size_t cap, uint32_t now_ms) {
  const size_t n = build_tx_frame(type, payload, len, out, cap);
  if (n == 0 || n > sizeof last_tx_) return 0;
  std::memcpy(last_tx_, out, n);
  last_tx_len_ = n;
  last_tx_ms_ = now_ms;
  have_tx_ = true;
  echo_expected_ = true;
  ++tx_total_;
  for (size_t i = 0; i < kPollAllowedTypeCount; ++i)
    if (kPollAllowedTypes[i] == type) ++tx_by_type_[i];
  return n;
}

size_t ReadOnlyClient::take_tx(uint8_t* out, size_t cap, uint32_t now_ms) {
  if (out == nullptr) return 0;
  if (state_ == PollState::Listening && reached(now_ms, start_ms_ + listen_ms_)) {
    state_ = PollState::Active;
    next_sm_ms_ = now_ms + (queried_ ? 10000 : 0);  // regulator już nas pyta: najpierw odpowiedzi
  }
  if (state_ != PollState::Active) return 0;

  // Stare zapytania nie dostają już odpowiedzi (ecoMAX przestał czekać).
  if (pending_device_.set && now_ms - pending_device_.t_ms > kPollResponseTtlMs) pending_device_ = Pending();
  if (pending_version_.set && now_ms - pending_version_.t_ms > kPollResponseTtlMs) pending_version_ = Pending();

  if (have_tx_ && now_ms - last_tx_ms_ < kPollTxGapMs) return 0;

  // Odpowiedzi: starsze zapytanie pierwsze, zaraz po zapytaniu (bez wymogu ciszy).
  if (pending_device_.set || pending_version_.set) {
    const bool version_first =
        pending_version_.set && (!pending_device_.set || pending_version_.seq < pending_device_.seq);
    if (version_first) {
      pending_version_ = Pending();
      return emit(kFrameTypeProgramVersionResponse, kProgramVersionPayload, sizeof kProgramVersionPayload, out, cap, now_ms);
    }
    pending_device_ = Pending();
    return emit(kTypeDeviceAvailable, kDeviceAvailablePayload, sizeof kDeviceAvailablePayload, out, cap, now_ms);
  }

  // Ramki własne tylko w ciszy.
  if (have_rx_ && now_ms - last_rx_ms_ < kPollQuietMs) return 0;

  const bool sensor_fresh = have_sd_ && now_ms - last_sd_ms_ < kPollSensorLossMs;
  if (!sensor_fresh && reached(now_ms, next_sm_ms_)) {
    // 3 szybkie próby co 5 s, potem co 60 s (bez zalewania magistrali).
    ++sm_attempts_;
    next_sm_ms_ = now_ms + (sm_attempts_ < 3 ? 5000 : 60000);
    return emit(kTypeStartMaster, nullptr, 0, out, cap, now_ms);
  }
  if (sensor_fresh && !schema_live_ && reached(now_ms, next_schema_ms_)) {
    // 3 próby co 3 s, potem co 60 s.
    if (schema_attempts_ < 255) ++schema_attempts_;
    next_schema_ms_ = now_ms + (schema_attempts_ < 3 ? 3000 : 60000);
    return emit(kTypeSchemaRequest, nullptr, 0, out, cap, now_ms);
  }
  return 0;
}

}  // namespace plumframe

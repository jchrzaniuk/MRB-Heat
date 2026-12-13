// Licencja: MIT (c) Jakub Chrzaniuk.
#include "atmos_listener.h"

#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace atmos_listener_hub {

static const char *const TAG = "atmos_listener";

// --- rejestracja encji --------------------------------------------------------

void AtmosListener::add_value(atmosframe::Key key, uint8_t channel, sensor::Sensor *s) {
  this->sensors_.push_back({s, false, key, channel, ::atmos_listener::Diag::FramesOk, false, {}, 0.0, false});
}
void AtmosListener::add_diag(::atmos_listener::Diag d, sensor::Sensor *s) {
  this->sensors_.push_back({s, true, atmosframe::Key::BoilerTemp, 0, d, false, {}, 0.0, false});
}
void AtmosListener::add_frame_age(sensor::Sensor *s) {
  this->sensors_.push_back({s, true, atmosframe::Key::BoilerTemp, 0, ::atmos_listener::Diag::FramesOk, true, {}, 0.0, false});
}
void AtmosListener::add_flag(atmosframe::Key key, uint8_t channel, binary_sensor::BinarySensor *s) {
  this->binaries_.push_back({s, BinKind::Flag, key, channel, {}, false, false});
}
void AtmosListener::add_data_fresh(binary_sensor::BinarySensor *s) {
  this->binaries_.push_back({s, BinKind::DataFresh, atmosframe::Key::BoilerPump, 0, {}, false, false});
}

// --- setup --------------------------------------------------------------------

void AtmosListener::setup() {
  // DE jako wyjście LOW = odbiór. Pierwsza rzecz po starcie firmware. Do tej chwili
  // (bootloader, start ESP-IDF) pin jest wejściem: tego z poziomu firmware nie da się skrócić.
  if (this->de_pin_ != nullptr) {
    this->de_pin_->setup();
    this->de_pin_->pin_mode(gpio::FLAG_OUTPUT);
    this->de_pin_->digital_write(false);
  }

  this->core_ = new ::atmos_listener::Core();
  this->core_->set_stale_timeout_ms(this->data_timeout_ms_);

  for (auto &b : this->sensors_) b.gate.configure(this->pub_min_ms_, this->pub_max_ms_);
  for (auto &b : this->binaries_) b.gate.configure(this->pub_min_ms_, this->pub_max_ms_);
}

void AtmosListener::dump_config() {
  ESP_LOGCONFIG(TAG, "ATMOS ACD (ATMOSNET, tryb pasywny, tylko nasluch):");
  LOG_PIN("  DE (wymuszone LOW): ", this->de_pin_);
  ESP_LOGCONFIG(TAG,
                "  Timeout danych: %u ms, publikacja: zmiana po >= %u ms, odswiezanie co %u ms\n"
                "  Encje: %u sensorow, %u binarnych",
                static_cast<unsigned>(this->data_timeout_ms_), static_cast<unsigned>(this->pub_min_ms_),
                static_cast<unsigned>(this->pub_max_ms_), static_cast<unsigned>(this->sensors_.size()),
                static_cast<unsigned>(this->binaries_.size()));
}

// --- loop ---------------------------------------------------------------------

void AtmosListener::loop() {
  if (this->core_ == nullptr || this->uart_ == nullptr) return;
  const uint32_t now = millis();

  // Odczyt UART: available() i read_array(). Nic nie jest nadawane.
  uint8_t buf[256];
  size_t budget = 2048;
  while (budget > 0) {
    size_t avail = this->uart_->available();
    if (avail == 0) break;
    if (avail > sizeof buf) avail = sizeof buf;
    if (avail > budget) avail = budget;
    if (!this->uart_->read_array(buf, avail)) break;
    budget -= avail;
    this->core_->feed(buf, avail, now);
  }

  if (now - this->last_poll_ms_ >= 500) {
    this->last_poll_ms_ = now;
    this->poll_();
  }
}

static bool differs(bool had, double a, bool have, double b) {
  if (had != have) return true;
  if (!have) return false;
  return a != b;
}

void AtmosListener::poll_() {
  const uint32_t now = millis();

  for (auto &b : this->sensors_) {
    double v = 0;
    bool got = false;
    if (b.is_age) {
      uint32_t age = 0;
      got = this->core_->frame_age_ms(now, &age);
      v = static_cast<double>(age / 1000u);
    } else if (b.is_diag) {
      got = true;
      v = static_cast<double>(this->core_->diag(b.diag));
    } else {
      got = this->core_->get_value(b.key, b.channel, now, &v);
    }
    if (!b.gate.due(differs(b.last_valid, b.last, got, v), now)) continue;
    b.last_valid = got;
    b.last = v;
    b.sensor->publish_state(got ? static_cast<float>(v) : NAN);  // brak danych = NaN, nie 0
  }

  for (auto &b : this->binaries_) {
    bool v = false, got = false;
    if (b.kind == BinKind::DataFresh) {
      got = true;  // zawsze znamy odpowiedź
      v = this->core_->data_fresh(now);
    } else {
      got = this->core_->get_flag(b.key, b.channel, now, &v);
    }
    const bool changed = b.last_valid != got || (got && b.last != v);
    if (!b.gate.due(changed, now)) continue;
    b.last_valid = got;
    b.last = v;
    if (got) b.sensor->publish_state(v);
    else b.sensor->invalidate_state();
  }
}

}  // namespace atmos_listener_hub
}  // namespace esphome

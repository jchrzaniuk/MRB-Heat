// Cienka warstwa ESPHome nad atmos_core (logika) i lib/atmosframe (ramki i telemetria).
// Tylko nasłuch: czyta bajty z UART-a i nic nie nadaje (nie ma tu żadnej ścieżki zapisu).
// Licencja: MIT (c) Jakub Chrzaniuk.
#pragma once

#include <cstdint>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart_component.h"

#include "atmos_core.h"

namespace esphome {
namespace atmos_listener_hub {

enum class BinKind : uint8_t { Flag, DataFresh };

struct SensorBinding {
  sensor::Sensor *sensor;
  bool is_diag;  // licznik albo wiek ramki (is_age); inaczej wartość pary klucz+kanał
  atmosframe::Key key;
  uint8_t channel;
  ::atmos_listener::Diag diag;
  bool is_age;
  ::atmos_listener::PublishGate gate;
  double last;
  bool last_valid;
};

struct BinBinding {
  binary_sensor::BinarySensor *sensor;
  BinKind kind;
  atmosframe::Key key;
  uint8_t channel;
  ::atmos_listener::PublishGate gate;
  bool last;
  bool last_valid;
};

class AtmosListener : public Component {
 public:
  void set_uart(uart::UARTComponent *uart) { this->uart_ = uart; }
  void set_de_pin(GPIOPin *pin) { this->de_pin_ = pin; }
  void set_data_timeout(uint32_t ms) { this->data_timeout_ms_ = ms; }
  void set_publish_intervals(uint32_t min_ms, uint32_t max_ms) {
    this->pub_min_ms_ = min_ms;
    this->pub_max_ms_ = max_ms;
  }

  void add_value(atmosframe::Key key, uint8_t channel, sensor::Sensor *s);
  void add_diag(::atmos_listener::Diag d, sensor::Sensor *s);
  void add_frame_age(sensor::Sensor *s);
  void add_flag(atmosframe::Key key, uint8_t channel, binary_sensor::BinarySensor *s);
  void add_data_fresh(binary_sensor::BinarySensor *s);

  void setup() override;
  void loop() override;
  void dump_config() override;
  // Najwcześniej, jak się da (przed UART-em i resztą), żeby DE było LOW (odbiór).
  float get_setup_priority() const override { return setup_priority::BUS + 10.0f; }

 protected:
  void poll_();

  uart::UARTComponent *uart_{nullptr};
  GPIOPin *de_pin_{nullptr};
  uint32_t data_timeout_ms_{60000};
  uint32_t pub_min_ms_{5000};
  uint32_t pub_max_ms_{60000};

  ::atmos_listener::Core *core_{nullptr};
  uint32_t last_poll_ms_{0};

  std::vector<SensorBinding> sensors_;
  std::vector<BinBinding> binaries_;
};

}  // namespace atmos_listener_hub
}  // namespace esphome

// Cienka warstwa ESPHome nad plum_core (logika) i lib/plumframe (dekoder).
// Domyślnie pasywny: tylko czyta bajty z UART-a i nic nie nadaje. Z `polling: true` nadaje
// wyłącznie ramki z plumframe::ReadOnlyClient (typy 25, 85, 176, 192; odczyt, bez sterowania).
// Ścieżka nadawania to jedno miejsce: PlumListener::transmit_() w plum_listener.cpp.
// Licencja: MIT (c) Jakub Chrzaniuk.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/preferences.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart_component.h"

#include "plum_core.h"

#ifdef USE_ESP32
#include <esp_http_server.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#endif

namespace esphome {
namespace plum_listener_hub {

enum class TextKind : uint8_t { State, ProgramVersion, Module, SchemaStatus, PollingState };
enum class BinKind : uint8_t { Output, Pump, DataFresh };

struct SensorBinding {
  sensor::Sensor *sensor;
  bool is_regdata;
  ::plum_listener::Metric metric;
  uint16_t param_id;
  float scale;
  ::plum_listener::PublishGate gate;
  double last;
  bool last_valid;
};

struct TextBinding {
  text_sensor::TextSensor *sensor;
  TextKind kind;
  uint8_t index;
  ::plum_listener::PublishGate gate;
  std::string last;
  bool last_valid;
};

struct BinBinding {
  binary_sensor::BinarySensor *sensor;
  BinKind kind;
  uint8_t index;
  ::plum_listener::PublishGate gate;
  bool last;
  bool last_valid;
};

class PlumListener : public Component {
 public:
  void set_uart(uart::UARTComponent *uart) { this->uart_ = uart; }
  void set_de_pin(GPIOPin *pin) { this->de_pin_ = pin; }
  void set_polling(bool on, uint32_t listen_ms) {
    this->polling_ = on;
    this->listen_ms_ = listen_ms;
  }
  void set_dump_buffer_size(uint32_t n) { this->dump_size_ = n; }
  void set_dump_fallback_size(uint32_t n) { this->dump_fallback_size_ = n; }
  void set_dump_port(uint16_t port) { this->dump_port_ = port; }
  void set_data_timeout(uint32_t ms) { this->data_timeout_ms_ = ms; }
  void set_publish_intervals(uint32_t min_ms, uint32_t max_ms) {
    this->pub_min_ms_ = min_ms;
    this->pub_max_ms_ = max_ms;
  }

  struct SchemaBlob {
    uint16_t len;
    uint8_t data[1000];  // >= plumframe::kMaxFrameSize
  };

  void add_metric(::plum_listener::Metric m, sensor::Sensor *s);
  void add_regdata(uint16_t param_id, float scale, sensor::Sensor *s);
  void add_text(TextKind kind, uint8_t index, text_sensor::TextSensor *s);
  void add_binary(BinKind kind, uint8_t index, binary_sensor::BinarySensor *s);

  void setup() override;
  void loop() override;
  void dump_config() override;
  // Najwcześniej, jak się da (przed UART-em i resztą), żeby DE było LOW (odbiór).
  float get_setup_priority() const override { return setup_priority::BUS + 10.0f; }

#ifdef USE_ESP32
  // używane przez handlery HTTP (wątek serwera)
  esp_err_t handle_dump_(httpd_req_t *req);
  esp_err_t handle_clear_(httpd_req_t *req);
  esp_err_t handle_index_(httpd_req_t *req);
#endif

 protected:
#ifdef USE_ESP32
  void start_dump_server_();
  bool dump_server_tried_{false};
#endif
  void poll_();
  void transmit_(const uint8_t *data, size_t len);
  void persist_schema_();
  void lock_();
  void unlock_();

  uart::UARTComponent *uart_{nullptr};
  GPIOPin *de_pin_{nullptr};
  bool polling_{false};
  uint32_t listen_ms_{60000};
  uint32_t dump_size_{1024 * 1024};
  uint32_t dump_fallback_size_{16 * 1024};
  uint16_t dump_port_{8080};
  uint32_t data_timeout_ms_{60000};
  uint32_t pub_min_ms_{5000};
  uint32_t pub_max_ms_{60000};

  ::plum_listener::Core *core_{nullptr};
  uint8_t *dump_buf_{nullptr};
  bool dump_in_psram_{false};
  uint32_t last_poll_ms_{0};

  std::vector<SensorBinding> sensors_;
  std::vector<TextBinding> texts_;
  std::vector<BinBinding> binaries_;

  ESPPreferenceObject schema_pref_;
  SchemaBlob *blob_{nullptr};

#ifdef USE_ESP32
  SemaphoreHandle_t mutex_{nullptr};
  httpd_handle_t httpd_{nullptr};
#endif
};

}  // namespace plum_listener_hub
}  // namespace esphome

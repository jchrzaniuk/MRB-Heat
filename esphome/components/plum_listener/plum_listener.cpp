// Licencja: MIT (c) Jakub Chrzaniuk.
#include "plum_listener.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace plum_listener_hub {

static const char *const TAG = "plum_listener";

static_assert(sizeof(PlumListener::SchemaBlob::data) >= plumframe::kMaxFrameSize, "blob za maly na schemat");

// --- rejestracja encji --------------------------------------------------------

void PlumListener::add_metric(::plum_listener::Metric m, sensor::Sensor *s) {
  this->sensors_.push_back({s, false, m, 0, 1.0f, {}, 0.0, false});
}
void PlumListener::add_regdata(uint16_t param_id, float scale, sensor::Sensor *s) {
  this->sensors_.push_back({s, true, ::plum_listener::Metric::TempBase, param_id, scale, {}, 0.0, false});
}
void PlumListener::add_text(TextKind kind, uint8_t index, text_sensor::TextSensor *s) {
  this->texts_.push_back({s, kind, index, {}, std::string(), false});
}
void PlumListener::add_binary(BinKind kind, uint8_t index, binary_sensor::BinarySensor *s) {
  this->binaries_.push_back({s, kind, index, {}, false, false});
}

void PlumListener::lock_() {
#ifdef USE_ESP32
  if (this->mutex_ != nullptr) xSemaphoreTake(this->mutex_, portMAX_DELAY);
#endif
}
void PlumListener::unlock_() {
#ifdef USE_ESP32
  if (this->mutex_ != nullptr) xSemaphoreGive(this->mutex_);
#endif
}

#ifdef USE_ESP32
static esp_err_t dump_trampoline(httpd_req_t *r) { return static_cast<PlumListener *>(r->user_ctx)->handle_dump_(r); }
static esp_err_t clear_trampoline(httpd_req_t *r) { return static_cast<PlumListener *>(r->user_ctx)->handle_clear_(r); }
static esp_err_t index_trampoline(httpd_req_t *r) { return static_cast<PlumListener *>(r->user_ctx)->handle_index_(r); }
#endif

// --- setup --------------------------------------------------------------------

void PlumListener::setup() {
  // 1. DE jako wyjście LOW = odbiór. Pierwsza rzecz po starcie firmware. Do tej chwili
  //    (bootloader, start ESP-IDF) pin jest wejściem: tego z poziomu firmware nie da się skrócić.
  if (this->de_pin_ != nullptr) {
    this->de_pin_->setup();
    this->de_pin_->pin_mode(gpio::FLAG_OUTPUT);
    this->de_pin_->digital_write(false);
  }

#ifdef USE_ESP32
  this->mutex_ = xSemaphoreCreateMutex();
#endif

  this->core_ = new ::plum_listener::Core();
  this->core_->set_stale_timeout_ms(this->data_timeout_ms_);
  if (this->polling_ && this->de_pin_ != nullptr) this->core_->enable_polling(millis(), this->listen_ms_);

  // 2. Bufor zrzutu: najpierw PSRAM, potem mały bufor w pamięci wewnętrznej.
  if (this->dump_size_ >= ::plum_listener::Core::kMinDumpBuffer) {
    RAMAllocator<uint8_t> ext(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
    this->dump_buf_ = ext.allocate(this->dump_size_);
    if (this->dump_buf_ != nullptr) {
      this->dump_in_psram_ = true;
      this->core_->set_dump_buffer(this->dump_buf_, this->dump_size_);
    }
  }
  if (this->dump_buf_ == nullptr && this->dump_fallback_size_ >= ::plum_listener::Core::kMinDumpBuffer) {
    RAMAllocator<uint8_t> internal(RAMAllocator<uint8_t>::ALLOC_INTERNAL);
    this->dump_buf_ = internal.allocate(this->dump_fallback_size_);
    if (this->dump_buf_ != nullptr) this->core_->set_dump_buffer(this->dump_buf_, this->dump_fallback_size_);
  }

  // 3. Schemat RegulatorData z pamięci trwałej (jeśli jest).
  this->blob_ = new SchemaBlob();
  std::memset(this->blob_, 0, sizeof(SchemaBlob));
  this->schema_pref_ = global_preferences->make_preference<SchemaBlob>(fnv1_hash("plum_listener_regdata_schema"));
  if (this->schema_pref_.load(this->blob_)) {
    if (this->blob_->len > 0 && this->blob_->len <= sizeof(this->blob_->data) &&
        this->core_->load_schema(this->blob_->data, this->blob_->len)) {
      ESP_LOGI(TAG, "Schemat RegulatorData wczytany z pamieci trwalej (%u bajtow, %u wpisow)",
               static_cast<unsigned>(this->blob_->len), static_cast<unsigned>(this->core_->schema_entries()));
    } else {
      ESP_LOGW(TAG, "Zapisany schemat RegulatorData jest nieczytelny, pomijam");
    }
  }

  for (auto &b : this->sensors_) b.gate.configure(this->pub_min_ms_, this->pub_max_ms_);
  for (auto &b : this->texts_) b.gate.configure(this->pub_min_ms_, this->pub_max_ms_);
  for (auto &b : this->binaries_) b.gate.configure(this->pub_min_ms_, this->pub_max_ms_);

  // 4. Serwer zrzutu startuje w loop(), po połączeniu z siecią: w setup() stos
  //    lwIP nie jest jeszcze gotowy (komponent startuje przed Wi-Fi).
}

#ifdef USE_ESP32
void PlumListener::start_dump_server_() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = this->dump_port_;
  cfg.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 7;  // nie koliduje z httpd web_servera
  cfg.max_open_sockets = 2;
  cfg.max_uri_handlers = 4;
  cfg.stack_size = 6144;
  cfg.lru_purge_enable = true;
  if (httpd_start(&this->httpd_, &cfg) == ESP_OK) {
    const struct {
      const char *uri;
      httpd_method_t method;
      esp_err_t (*fn)(httpd_req_t *);
    } routes[] = {{"/plum/dump.txt", HTTP_GET, dump_trampoline},
                  {"/plum/clear", HTTP_POST, clear_trampoline},
                  {"/plum/", HTTP_GET, index_trampoline}};
    for (const auto &r : routes) {
      httpd_uri_t u;
      std::memset(&u, 0, sizeof u);
      u.uri = r.uri;
      u.method = r.method;
      u.handler = r.fn;
      u.user_ctx = this;
      httpd_register_uri_handler(this->httpd_, &u);
    }
  } else {
    ESP_LOGE(TAG, "Nie udalo sie uruchomic serwera zrzutu na porcie %u", this->dump_port_);
    this->httpd_ = nullptr;
  }
}
#endif

void PlumListener::dump_config() {
  if (this->polling_) {
    ESP_LOGCONFIG(TAG, "Plum ecoMAX (odpytywanie tylko do odczytu jako ecoNET, okno nasluchu %u ms; ramki 25, 85, 176, 192):",
                  static_cast<unsigned>(this->listen_ms_));
  } else {
    ESP_LOGCONFIG(TAG, "Plum ecoMAX (tryb pasywny, tylko odczyt):");
  }
  LOG_PIN("  DE (wymuszone LOW): ", this->de_pin_);
  ESP_LOGCONFIG(TAG,
                "  Bufor zrzutu: %u B (%s), zadany %u B\n"
                "  Port zrzutu: %u%s\n"
                "  Timeout danych: %u ms, publikacja: zmiana po >= %u ms, odswiezanie co %u ms\n"
                "  Encje: %u sensorow, %u tekstowych, %u binarnych",
                static_cast<unsigned>(this->core_ != nullptr ? this->core_->dump_capacity() : 0),
                this->dump_in_psram_ ? "PSRAM" : "pamiec wewnetrzna", static_cast<unsigned>(this->dump_size_),
                static_cast<unsigned>(this->dump_port_), this->dump_port_ == 0 ? " (wylaczony)" : "",
                static_cast<unsigned>(this->data_timeout_ms_), static_cast<unsigned>(this->pub_min_ms_),
                static_cast<unsigned>(this->pub_max_ms_), static_cast<unsigned>(this->sensors_.size()),
                static_cast<unsigned>(this->texts_.size()), static_cast<unsigned>(this->binaries_.size()));
}

// --- loop ---------------------------------------------------------------------

void PlumListener::loop() {
  if (this->core_ == nullptr || this->uart_ == nullptr) return;
  const uint32_t now = millis();

#ifdef USE_ESP32
  if (!this->dump_server_tried_ && this->dump_port_ != 0 && network::is_connected()) {
    this->dump_server_tried_ = true;
    this->start_dump_server_();
  }
#endif

  // Odczyt UART: available() i read_array(). Nadawanie tylko w transmit_() (tryb polling).
  uint8_t buf[256];
  size_t budget = 2048;
  while (budget > 0) {
    size_t avail = this->uart_->available();
    if (avail == 0) break;
    if (avail > sizeof buf) avail = sizeof buf;
    if (avail > budget) avail = budget;
    if (!this->uart_->read_array(buf, avail)) break;
    budget -= avail;
    this->lock_();
    this->core_->feed(buf, avail, now);
    this->unlock_();
  }

  if (this->polling_ && this->de_pin_ != nullptr) {
    uint8_t tx[::plumframe::kPollMaxTxFrame];
    this->lock_();
    const size_t n = this->core_->take_tx(tx, sizeof tx, now);
    this->unlock_();
    if (n > 0) this->transmit_(tx, n);
  }

  if (now - this->last_poll_ms_ >= 500) {
    this->last_poll_ms_ = now;
    this->poll_();
  }
}

// JEDYNE miejsce zapisu na UART. Dostaje wyłącznie ramkę z take_tx() (ReadOnlyClient).
// DE wysoko -> zapis -> flush() (czeka na koniec nadawania) -> DE nisko.
// Niezweryfikowane bez płytki: moment opadnięcia DE względem ostatniego bitu i echo nakładki.
void PlumListener::transmit_(const uint8_t *data, size_t len) {
  this->de_pin_->digital_write(true);
  this->uart_->write_array(data, len);
  this->uart_->flush();
  this->de_pin_->digital_write(false);
}

static bool differs(bool had, double a, bool have, double b) {
  if (had != have) return true;
  if (!have) return false;
  return a != b;
}

void PlumListener::poll_() {
  const uint32_t now = millis();

  for (auto &b : this->sensors_) {
    double v = 0;
    this->lock_();
    const bool got = b.is_regdata ? this->core_->get_regdata(b.param_id, now, &v) : this->core_->get_metric(b.metric, now, &v);
    this->unlock_();
    if (got && b.is_regdata) v *= b.scale;
    if (!b.gate.due(differs(b.last_valid, b.last, got, v), now)) continue;
    b.last_valid = got;
    b.last = v;
    b.sensor->publish_state(got ? static_cast<float>(v) : NAN);  // brak danych = NaN, nie 0
  }

  for (auto &b : this->texts_) {
    char tmp[40];
    std::string v;
    bool got = false;
    uint8_t st = 0;
    this->lock_();
    switch (b.kind) {
      case TextKind::State: {
        got = this->core_->get_state(now, &st);
        if (got) {
          const char *n = ::plum_listener::device_state_name(st);
          v = n != nullptr ? n : "unknown_" + std::to_string(st);
        }
        break;
      }
      case TextKind::ProgramVersion:
        got = this->core_->get_program_version(tmp, sizeof tmp);
        if (got) v = tmp;
        break;
      case TextKind::Module:
        got = this->core_->get_module_version(b.index, now, tmp, sizeof tmp);
        if (got) v = tmp;
        break;
      case TextKind::SchemaStatus:
        got = true;
        v = this->core_->schema_status_text();
        break;
      case TextKind::PollingState:
        got = true;
        v = this->core_->polling_state_text();
        break;
    }
    this->unlock_();
    const bool changed = b.last_valid != got || (got && b.last != v);
    if (!b.gate.due(changed, now)) continue;
    b.last_valid = got;
    b.last = v;
    if (got) b.sensor->publish_state(v);
    else b.sensor->publish_state("unknown");  // tekst nie ma stanu niedostepny; HA traktuje "unknown" jako nieznany
  }

  for (auto &b : this->binaries_) {
    bool v = false, got = false;
    this->lock_();
    switch (b.kind) {
      case BinKind::Output: got = this->core_->get_output(b.index, now, &v); break;
      case BinKind::Pump: got = this->core_->get_pump_flag(b.index, now, &v); break;
      case BinKind::DataFresh: {
        uint32_t age = 0;
        got = true;  // zawsze znamy odpowiedz
        v = this->core_->frame_age_ms(now, &age) && (this->data_timeout_ms_ == 0 || age <= this->data_timeout_ms_);
        break;
      }
    }
    this->unlock_();
    const bool changed = b.last_valid != got || (got && b.last != v);
    if (!b.gate.due(changed, now)) continue;
    b.last_valid = got;
    b.last = v;
    if (got) b.sensor->publish_state(v);
    else b.sensor->invalidate_state();
  }

  this->persist_schema_();
}

void PlumListener::persist_schema_() {
  size_t len = 0;
  this->lock_();
  const bool dirty = this->core_->schema_dirty();
  if (dirty) {
    const uint8_t *raw = this->core_->schema_raw(&len);
    if (len > 0 && len <= sizeof(this->blob_->data)) {
      this->blob_->len = static_cast<uint16_t>(len);
      std::memcpy(this->blob_->data, raw, len);
    } else {
      len = 0;
    }
  }
  this->unlock_();
  if (!dirty) return;
  if (len == 0 || !this->schema_pref_.save(this->blob_)) {
    ESP_LOGW(TAG, "Nie udalo sie zapisac schematu RegulatorData (ponowie)");
    return;
  }
  this->lock_();
  this->core_->schema_saved();
  this->unlock_();
  ESP_LOGI(TAG, "Zapisano schemat RegulatorData w pamieci trwalej (%u bajtow)", static_cast<unsigned>(len));
}

// --- HTTP: lokalny zrzut ------------------------------------------------------

#ifdef USE_ESP32

static bool query_flag(httpd_req_t *req, const char *key, char *val, size_t cap) {
  char q[96];
  if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) return false;
  return httpd_query_key_value(q, key, val, cap) == ESP_OK;
}

esp_err_t PlumListener::handle_dump_(httpd_req_t *req) {
  char val[16];
  const bool clear = query_flag(req, "clear", val, sizeof val) && std::strcmp(val, "1") == 0;
  size_t limit = 0;  // bez limitu; ?limit=N obcina zrzut (znacznik #TRUNCATED)
  if (query_flag(req, "limit", val, sizeof val)) limit = static_cast<size_t>(std::strtoul(val, nullptr, 10));

  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"plum-dump.txt\"");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");

  ::plum_listener::DumpCursor cur;
  char head[200];
  this->lock_();
  const plumframe::Stats &s = this->core_->stats();
  const int hn = std::snprintf(head, sizeof head,
                               "# plum_listener (ESPHome, tryb pasywny) frames_ok=%u crc=%u end=%u len=%u junk=%u bytes_in=%llu\n"
                               "# format: t_ms status hex  (patrz lib/plumframe/README.md)\n",
                               this->polling_ ? (std::strcmp(this->core_->polling_state_text(), "blocked_econet") == 0
                            ? "Odpytywanie tylko do odczytu: ZABLOKOWANE (wykryto ecoNET300 na magistrali), nic nie nadaje."
                            : "Odpytywanie tylko do odczytu: nadaje wy&#322;&#261;cznie ramki 25, 85, 176, 192 jako ecoNET, bez sterowania.")
                     : "Tryb pasywny: urz&#261;dzenie tylko s&#322;ucha magistrali, niczego nie nadaje.",
      static_cast<unsigned>(s.frames_ok), static_cast<unsigned>(s.err_crc),
                               static_cast<unsigned>(s.err_end), static_cast<unsigned>(s.err_len),
                               static_cast<unsigned>(s.err_junk), static_cast<unsigned long long>(s.bytes_in));
  this->core_->dump_begin(&cur, limit);
  this->unlock_();
  if (hn > 0 && httpd_resp_send_chunk(req, head, static_cast<ssize_t>(hn < static_cast<int>(sizeof head) ? hn : sizeof head - 1)) != ESP_OK)
    return ESP_FAIL;

  char chunk[1024];
  while (true) {
    this->lock_();
    const size_t n = this->core_->dump_read(&cur, chunk, sizeof chunk);
    this->unlock_();
    if (n > 0 && httpd_resp_send_chunk(req, chunk, static_cast<ssize_t>(n)) != ESP_OK) return ESP_FAIL;  // klient zerwal: nic nie czyscimy
    if (cur.done() && n == 0) break;
    if (n == 0 && !cur.done()) break;  // nie powinno sie zdarzyc
  }
  if (httpd_resp_send_chunk(req, nullptr, 0) != ESP_OK) return ESP_FAIL;
  if (clear) {
    this->lock_();
    this->core_->dump_clear_through(cur);  // tylko to, co klient dostal; nowsze zdarzenia zostaja
    this->unlock_();
  }
  return ESP_OK;
}

esp_err_t PlumListener::handle_clear_(httpd_req_t *req) {
  this->lock_();
  this->core_->dump_clear();
  this->unlock_();
  httpd_resp_set_status(req, "303 See Other");
  httpd_resp_set_hdr(req, "Location", "/plum/");
  return httpd_resp_send(req, nullptr, 0);
}

esp_err_t PlumListener::handle_index_(httpd_req_t *req) {
  char page[1800];
  this->lock_();
  const plumframe::Stats &s = this->core_->stats();
  const unsigned used = static_cast<unsigned>(this->core_->dump_used());
  const unsigned cap = static_cast<unsigned>(this->core_->dump_capacity());
  const int n = std::snprintf(
      page, sizeof page,
      "<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
      "<title>plum_listener</title><body style=\"font-family:sans-serif;max-width:40em;margin:1em auto;padding:0 1em\">"
      "<h1>plum_listener</h1>"
      "<p>%s Niczego nie wysy&#322;a na zewn&#261;trz. Oprogramowanie bez gwarancji.</p>"
      "<p>Ramki OK: %u &middot; b&#322;&#281;dy: crc %u, end %u, len %u, &#347;mieci %u<br>"
      "Zrzut: %u / %u B (%s)</p>"
      "<p><a href=\"/plum/dump.txt\">Pobierz zrzut (dump.txt)</a> &middot; "
      "<a href=\"/plum/dump.txt?clear=1\">pobierz i wyczy&#347;&#263;</a></p>"
      "<form method=post action=\"/plum/clear\"><button>Wyczy&#347;&#263; zrzut</button></form>"
      "<p>Zrzut do&#322;&#261;cz r&#281;cznie do issue (zobacz esphome/README.md).</p>",
      static_cast<unsigned>(s.frames_ok), static_cast<unsigned>(s.err_crc), static_cast<unsigned>(s.err_end),
      static_cast<unsigned>(s.err_len), static_cast<unsigned>(s.err_junk), used, cap,
      this->dump_in_psram_ ? "PSRAM" : "RAM");
  this->unlock_();
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, page, n > 0 && n < static_cast<int>(sizeof page) ? n : static_cast<ssize_t>(sizeof page) - 1);
}

#endif  // USE_ESP32

}  // namespace plum_listener_hub
}  // namespace esphome

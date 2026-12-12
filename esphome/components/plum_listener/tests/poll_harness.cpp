// Harness hosta dla trybu odpytywania: plum_core + klient tylko do odczytu połączone przez TCP
// z emulatorem (tools/plum_sim.py --tcp). Odpowiednik pętli loop() z plum_listener.cpp:
// odczyt bajtów -> feed(), potem take_tx() -> nadanie. Po czasie duration_ms drukuje podsumowanie
// (klucz=wartość), które czyta tools/test_poll_e2e.py.
//
//   poll_harness HOST PORT LISTEN_MS DURATION_MS
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "plum_core.h"

using plum_listener::Core;
using plum_listener::Metric;

static uint32_t now_ms() {
  static const auto t0 = std::chrono::steady_clock::now();
  return static_cast<uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}

int main(int argc, char** argv) {
  if (argc != 5) {
    std::fprintf(stderr, "użycie: %s HOST PORT LISTEN_MS DURATION_MS\n", argv[0]);
    return 2;
  }
  const uint32_t listen_ms = static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10));
  const uint32_t duration_ms = static_cast<uint32_t>(std::strtoul(argv[4], nullptr, 10));

  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr;
  std::memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(std::strtoul(argv[2], nullptr, 10)));
  if (inet_pton(AF_INET, argv[1], &addr.sin_addr) != 1 || connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
    std::perror("connect");
    return 2;
  }

  static uint8_t dump[256 * 1024];
  Core core;
  core.set_dump_buffer(dump, sizeof dump);
  core.enable_polling(now_ms(), listen_ms);

  uint32_t tx_writes = 0;
  uint8_t buf[1024];
  while (now_ms() < duration_ms) {
    pollfd p{fd, POLLIN, 0};
    if (poll(&p, 1, 5) > 0 && (p.revents & POLLIN)) {
      const ssize_t n = recv(fd, buf, sizeof buf, 0);
      if (n <= 0) break;
      core.feed(buf, static_cast<size_t>(n), now_ms());
    }
    uint8_t tx[plumframe::kPollMaxTxFrame];
    const size_t n = core.take_tx(tx, sizeof tx, now_ms());
    if (n > 0 && send(fd, tx, n, 0) == static_cast<ssize_t>(n)) ++tx_writes;
  }
  close(fd);

  // Zrzut: policz linie #TX.
  plum_listener::DumpCursor cur;
  core.dump_begin(&cur, 0);
  std::vector<char> text;
  char chunk[4096];
  for (;;) {
    const size_t n = core.dump_read(&cur, chunk, sizeof chunk);
    if (n == 0) break;
    text.insert(text.end(), chunk, chunk + n);
  }
  text.push_back('\0');
  unsigned dump_tx = 0;
  for (const char* s = text.data(); (s = std::strstr(s, "#TX ")) != nullptr; ++s) ++dump_tx;

  double v = 0;
  const uint32_t now = now_ms();
  std::printf("state=%s\n", core.polling_state_text());
  std::printf("sensor_seen=%s\n", core.get_metric(Metric::SensorAgeS, now, &v) ? "yes" : "no");
  std::printf("frames_ok=%.0f\n", core.get_metric(Metric::FramesOk, now, &v) ? v : -1.0);
  std::printf("schema=%s\n", core.schema_status_text());
  std::printf("heating_temp=%s\n", core.get_metric(Metric::TempBase, now, &v) ? "yes" : "no");
  std::printf("tx_writes=%u\n", tx_writes);
  std::printf("tx_total=%u\n", core.polling().tx_total());
  for (uint8_t t : plumframe::kPollAllowedTypes) std::printf("tx_%u=%u\n", t, core.polling().tx_count(t));
  std::printf("dump_tx_lines=%u\n", dump_tx);
  return 0;
}

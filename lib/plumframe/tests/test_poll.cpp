// Testy klienta odpytywania tylko do odczytu (plumframe/read_only_client.h):
// jednostkowe (odpowiedzi 176/192 bajt w bajt z PyPlumIO, okno nasłuchu, blokada ecoNET,
// echo własnej ramki, cisza 30 ms, ponawianie 25 i 85) oraz fuzz: każda nadana ramka ma
// typ z {25, 85, 176, 192}, nadawcę 0x56, odbiorcę 0x45.
#include <cstdint>
#include <cstring>
#include <vector>

#include "minitest.h"
#include "plumframe/frame.h"
#include "plumframe/read_only_client.h"
#include "poll_fixture.h"

using namespace plumframe;

namespace {

using Bytes = std::vector<uint8_t>;

// Parser + klient połączone tak jak w plum_core: bajty -> on_rx_bytes, zdarzenia -> on_event.
struct Rig {
  Parser parser{&Rig::on_event_, this};
  ReadOnlyClient client;
  static void on_event_(void* ctx, const Event& ev) { static_cast<Rig*>(ctx)->client.on_event(ev); }

  void rx(const Bytes& b, uint32_t t) {
    client.on_rx_bytes(t);
    parser.feed(b.data(), b.size(), t);
  }
  void rx_frame(uint8_t rcp, uint8_t snd, uint8_t type, uint32_t t, const Bytes& payload = Bytes()) {
    rx(frame(rcp, snd, type, payload), t);
  }
  static Bytes frame(uint8_t rcp, uint8_t snd, uint8_t type, const Bytes& payload = Bytes()) {
    Bytes out(kMinFrameSize + payload.size());
    const size_t n = build_frame(out.data(), out.size(), rcp, snd, 48, 5, type, payload.data(), payload.size());
    out.resize(n);
    return out;
  }
  // take_tx -> ramka albo pusty wektor
  Bytes tx(uint32_t t) {
    uint8_t buf[kPollMaxTxFrame];
    const size_t n = client.take_tx(buf, sizeof buf, t);
    return Bytes(buf, buf + n);
  }
};

Bytes expected_tx(uint8_t type, const Bytes& payload = Bytes()) {
  return Rig::frame(0x45, 0x56, type, payload);
}
Bytes fx(const uint8_t* p, size_t n) { return Bytes(p, p + n); }

}  // namespace

TEST(poll_lista_typow_to_dokladnie_cztery) {
  CHECK_EQ(kPollAllowedTypeCount, static_cast<size_t>(4));
  CHECK(poll_type_allowed(25) && poll_type_allowed(85) && poll_type_allowed(176) && poll_type_allowed(192));
  size_t allowed = 0;
  for (int t = 0; t < 256; ++t) allowed += poll_type_allowed(static_cast<uint8_t>(t)) ? 1 : 0;
  CHECK_EQ(allowed, static_cast<size_t>(4));
}

TEST(poll_pasywny_domyslnie_nic_nie_nadaje) {
  Rig r;
  CHECK(r.client.state() == PollState::Passive);
  r.rx_frame(0x56, 0x45, 48, 100);
  r.rx_frame(0x56, 0x45, 64, 200);
  for (uint32_t t = 0; t < 200000; t += 997) CHECK(r.tx(t).empty());
  CHECK_EQ(r.client.tx_total(), 0u);
}

TEST(poll_okno_nasluchu_nic_nie_nadaje_potem_startmaster) {
  Rig r;
  r.client.start(1000, 60000);
  CHECK(r.client.state() == PollState::Listening);
  for (uint32_t t = 1000; t < 61000; t += 500) CHECK(r.tx(t).empty());
  CHECK(r.client.state() == PollState::Listening);
  const Bytes sm = r.tx(61000);
  CHECK(r.client.state() == PollState::Active);
  CHECK(sm == expected_tx(25));
  CHECK_EQ(sm.size(), kMinFrameSize);
  CHECK(r.tx(61001).empty());  // odstęp między nadaniami
}

TEST(poll_zapytania_w_oknie_nie_dostaja_odpowiedzi) {
  Rig r;
  r.client.start(0, 1000);
  r.rx_frame(0x56, 0x45, 48, 100);
  r.rx_frame(0x56, 0x45, 64, 101);
  CHECK(r.tx(500).empty());
  CHECK(r.tx(1000).empty());  // okno minęło, ale zapytania były dawno (nie ma co odpowiadać)
  CHECK(r.client.state() == PollState::Active);
}

TEST(poll_odpowiedzi_176_i_192_bajt_w_bajt_z_pyplumio) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);  // Active (i ewentualny StartMaster)
  r.rx_frame(0x56, 0x45, 48, 5000);
  const Bytes a = r.tx(5000);
  CHECK(a == expected_tx(176, fx(plumframe_fixture::kPyPlumIoDeviceAvailablePayload,
                                 sizeof plumframe_fixture::kPyPlumIoDeviceAvailablePayload)));
  r.rx_frame(0x56, 0x45, 64, 6000);
  const Bytes b = r.tx(6000);
  CHECK(b == expected_tx(192, fx(plumframe_fixture::kPyPlumIoProgramVersionPayload,
                                 sizeof plumframe_fixture::kPyPlumIoProgramVersionPayload)));
  CHECK_EQ(r.client.tx_count(176), 1u);
  CHECK_EQ(r.client.tx_count(192), 1u);
  // Ramka poprawna dla parsera: odbiorca 0x45, nadawca 0x56, typ nadawcy 48, wersja 5.
  Frame f;
  CHECK(parse_frame(a.data(), a.size(), &f) == Status::Ok);
  CHECK_EQ(f.recipient, 0x45);
  CHECK_EQ(f.sender, 0x56);
  CHECK_EQ(f.sender_type, 48);
  CHECK_EQ(f.econet_version, 5);
}

TEST(poll_dwa_zapytania_naraz_dwie_odpowiedzi_po_kolei_z_odstepem) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);
  r.rx_frame(0x56, 0x45, 64, 5000);
  r.rx_frame(0x56, 0x45, 48, 5000);
  const Bytes first = r.tx(5000);
  CHECK(first == expected_tx(192, fx(plumframe_fixture::kPyPlumIoProgramVersionPayload,
                                     sizeof plumframe_fixture::kPyPlumIoProgramVersionPayload)));
  CHECK(r.tx(5000 + kPollTxGapMs - 1).empty());
  const Bytes second = r.tx(5000 + kPollTxGapMs);
  CHECK(second == expected_tx(176, fx(plumframe_fixture::kPyPlumIoDeviceAvailablePayload,
                                      sizeof plumframe_fixture::kPyPlumIoDeviceAvailablePayload)));
}

TEST(poll_stare_zapytanie_bez_odpowiedzi) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);
  r.rx_frame(0x56, 0x45, 48, 5000);
  r.tx(5000 + kPollResponseTtlMs + 1);  // może wyjść StartMaster, ale nie 176
  CHECK_EQ(r.client.tx_count(176), 0u);
}

TEST(poll_brak_odpowiedzi_do_innych_adresow_i_od_innych_nadawcow) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);
  r.rx_frame(0x51, 0x45, 48, 5000);  // do ecoSTER
  r.rx_frame(0x51, 0x45, 64, 5000);
  r.rx_frame(0x00, 0x45, 48, 5000);  // broadcast
  r.rx_frame(0x56, 0x51, 48, 5000);  // od ecoSTER do 0x56
  r.rx_frame(0x56, 0x10, 64, 5000);  // od panelu
  CHECK(r.tx(5000).empty());
  CHECK(r.client.state() == PollState::Active);
  CHECK_EQ(r.client.tx_count(176) + r.client.tx_count(192), 0u);
}

TEST(poll_obca_ramka_0x56_blokuje_w_oknie) {
  Rig r;
  r.client.start(0, 1000);
  r.rx_frame(0x45, 0x56, 25, 100);  // ecoNET300 budzi regulator
  CHECK(r.client.state() == PollState::BlockedEcoNet);
  for (uint32_t t = 0; t < 300000; t += 1009) CHECK(r.tx(t).empty());
  r.rx_frame(0x56, 0x45, 48, 70000);
  CHECK(r.tx(70000).empty());
  CHECK_EQ(r.client.tx_total(), 0u);
}

TEST(poll_obca_ramka_0x56_blokuje_tez_pozniej_i_kasuje_odpowiedz) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);
  r.rx_frame(0x56, 0x45, 48, 5000);  // zapytanie czeka na odpowiedź
  r.rx_frame(0x45, 0x56, 85, 5001);  // obcy 0x56
  CHECK(r.client.state() == PollState::BlockedEcoNet);
  CHECK(r.tx(5002).empty());
  CHECK_EQ(r.client.tx_count(176), 0u);
}

TEST(poll_obca_odpowiedz_176_lub_192_blokuje) {
  for (uint8_t type : {uint8_t{176}, uint8_t{192}}) {
    Rig r;
    r.client.start(0, 1000);
    r.tx(1000);
    r.rx_frame(0x45, 0x51, type, 5000);  // ktoś inny odpowiada jako ecoNET
    CHECK(r.client.state() == PollState::BlockedEcoNet);
    CHECK(r.tx(70000).empty());
  }
}

TEST(poll_echo_wlasnej_ramki_nie_blokuje_ale_tylko_raz_i_w_oknie) {
  Rig r;
  r.client.start(0, 1000);
  const Bytes sm = r.tx(1000);
  CHECK(sm == expected_tx(25));
  r.rx(sm, 1004);  // echo bajt w bajt w ciągu 50 ms
  CHECK(r.client.state() == PollState::Active);
  r.rx(sm, 1010);  // drugi taki sam = nie echo
  CHECK(r.client.state() == PollState::BlockedEcoNet);

  Rig r2;
  r2.client.start(0, 1000);
  const Bytes sm2 = r2.tx(1000);
  r2.rx(sm2, 1000 + kPollEchoWindowMs + 1);  // za późno: to obca ramka
  CHECK(r2.client.state() == PollState::BlockedEcoNet);

  Rig r3;
  r3.client.start(0, 1000);
  const Bytes sm3 = r3.tx(1000);
  CHECK(!sm3.empty());
  r3.rx(Rig::frame(0x45, 0x56, 85), 1003);  // ramka od 0x56 inna niż nadana
  CHECK(r3.client.state() == PollState::BlockedEcoNet);
}

TEST(poll_ramki_wlasne_dopiero_po_30_ms_ciszy) {
  Rig r;
  r.client.start(0, 1000);
  r.rx_frame(0x00, 0x45, 8, 1000);  // ruch tuż przed końcem okna
  CHECK(r.tx(1000 + kPollQuietMs - 1).empty());
  CHECK(r.tx(1000 + kPollQuietMs) == expected_tx(25));
  // odpowiedź idzie bez wymogu ciszy
  r.rx_frame(0x56, 0x45, 48, 3000);
  CHECK(!r.tx(3000).empty());
}

TEST(poll_startmaster_ponawiany_z_limitem) {
  Rig r;
  r.client.start(0, 1000);
  std::vector<uint32_t> at;
  for (uint32_t t = 1000; t < 400000; t += 10)
    if (!r.tx(t).empty()) at.push_back(t);
  CHECK(at.size() >= 6);
  CHECK_EQ(at[0], 1000u);
  CHECK_EQ(at[1], 6000u);
  CHECK_EQ(at[2], 11000u);
  CHECK_EQ(at[3], 71000u);  // po 3 próbach co 60 s
  CHECK_EQ(at[4], 131000u);
  for (size_t i = 3; i + 1 < at.size(); ++i) CHECK_EQ(at[i + 1] - at[i], 60000u);
  CHECK_EQ(r.client.tx_count(25), static_cast<uint32_t>(at.size()));
  CHECK_EQ(r.client.tx_total(), static_cast<uint32_t>(at.size()));  // nic poza StartMaster
}

TEST(poll_startmaster_przerywa_sensordata_i_wraca_po_utracie) {
  Rig r;
  r.client.start(0, 1000);
  CHECK(r.tx(1000) == expected_tx(25));
  for (uint32_t t = 1500; t <= 20000; t += 1000) {
    r.rx_frame(0x56, 0x45, 53, t);
    CHECK(r.tx(t + 40) != expected_tx(25));  // SensorData płyną: bez StartMaster
  }
  CHECK(r.client.sensor_seen());
  CHECK(r.tx(20000 + kPollSensorLossMs + 100) == expected_tx(25));  // po utracie wraca
}

TEST(poll_regdata_schema_request_3_proby_co_3s_potem_co_60s) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);
  std::vector<uint32_t> at;
  for (uint32_t t = 2000; t < 300000; t += 10) {
    if (t % 1000 == 0) r.rx_frame(0x56, 0x45, 53, t);  // SensorData co sekundę
    const Bytes b = r.tx(t + 5);
    if (!b.empty()) {
      CHECK(b == expected_tx(85));
      at.push_back(t + 5);
    }
  }
  CHECK(at.size() >= 5);
  CHECK_EQ(at[1] - at[0], 3000u);
  CHECK_EQ(at[2] - at[1], 3000u);
  CHECK_EQ(at[3] - at[2], 60000u);
  CHECK_EQ(at[4] - at[3], 60000u);
}

TEST(poll_schemat_live_konczy_zapytania_85) {
  Rig r;
  r.client.start(0, 1000);
  r.tx(1000);
  r.rx_frame(0x56, 0x45, 53, 2000);
  CHECK(r.tx(2050) == expected_tx(85));
  r.rx_frame(0x56, 0x45, 213, 2100);  // schemat przyszedł
  CHECK(r.client.schema_live());
  for (uint32_t t = 2200; t < 200000; t += 100) {
    if (t % 1000 == 0) r.rx_frame(0x56, 0x45, 53, t);
    CHECK(r.tx(t + 50).empty());
  }
  CHECK_EQ(r.client.tx_count(85), 1u);
}

TEST(poll_regulator_juz_pyta_startmaster_dopiero_po_10s) {
  Rig r;
  r.client.start(0, 1000);
  r.rx_frame(0x56, 0x45, 48, 500);  // pyta już w oknie
  CHECK(r.tx(1000).empty());
  CHECK(r.tx(10999).empty());
  CHECK(r.tx(11000) == expected_tx(25));
}

// --- fuzz ---------------------------------------------------------------------

namespace {
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed ? seed : 1) {}
  uint32_t next() {
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  uint32_t below(uint32_t n) { return next() % n; }
};
}  // namespace

TEST(poll_fuzz_kazda_nadana_ramka_ma_typ_z_listy_nadawce_0x56_odbiorce_0x45) {
  static const uint8_t kInteresting[] = {0, 8, 24, 25, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 61, 64, 85,
                                         92, 93, 97, 112, 176, 177, 185, 192, 213, 255};
  static const uint8_t kAddr[] = {0x00, 0x10, 0x45, 0x51, 0x56, 0x7F, 0xFF};
  size_t total_tx = 0, blocked_runs = 0, active_tx_runs = 0;
  for (uint32_t seed = 1; seed <= 400; ++seed) {
    Rng rng(seed * 2654435761u);
    Rig r;
    uint32_t t = rng.below(100000);
    r.client.start(t, rng.below(4) == 0 ? 0 : rng.below(3000));
    Bytes last_tx;
    uint32_t last_tx_t = 0, last_rx_t = 0;
    bool have_tx = false, have_rx = false;
    size_t run_tx = 0;
    for (int step = 0; step < 600; ++step) {
      t += rng.below(8) == 0 ? rng.below(70000) : rng.below(120);
      switch (rng.below(7)) {
        case 0:  // losowe bajty
        case 1: {
          Bytes junk(1 + rng.below(40));
          for (auto& b : junk) b = static_cast<uint8_t>(rng.below(4) == 0 ? 0x68 : rng.next());
          r.rx(junk, t);
          have_rx = true;
          last_rx_t = t;
          break;
        }
        case 2:  // echo własnej ramki
          if (have_tx) {
            r.rx(last_tx, t);
            have_rx = true;
            last_rx_t = t;
          }
          break;
        default: {  // ramka o losowych adresach i typie (także ważnych dla klienta)
          const uint8_t type = rng.below(3) == 0 ? static_cast<uint8_t>(rng.next()) : kInteresting[rng.below(sizeof kInteresting)];
          Bytes payload(rng.below(3) == 0 ? rng.below(60) : 0);
          for (auto& b : payload) b = static_cast<uint8_t>(rng.next());
          const uint8_t rcp = rng.below(2) ? 0x56 : kAddr[rng.below(sizeof kAddr)];
          const uint8_t snd = rng.below(2) ? 0x45 : kAddr[rng.below(sizeof kAddr)];
          r.rx_frame(rcp, snd, type, t, payload);
          have_rx = true;
          last_rx_t = t;
        }
      }
      for (int k = 0; k < 2; ++k) {
        uint8_t buf[kPollMaxTxFrame];
        const PollState before = r.client.state();
        const size_t n = r.client.take_tx(buf, sizeof buf, t);
        if (n == 0) continue;
        ++run_tx;
        ++total_tx;
        Frame f;
        CHECK(parse_frame(buf, n, &f) == Status::Ok);
        CHECK(poll_type_allowed(f.frame_type));
        CHECK_EQ(f.sender, kPollSender);
        CHECK_EQ(f.recipient, kPollRecipient);
        CHECK_EQ(f.sender_type, kPollSenderType);
        CHECK_EQ(f.econet_version, kPollEconetVersion);
        if (f.frame_type == 25 || f.frame_type == 85) CHECK_EQ(f.payload_len, static_cast<size_t>(0));
        if (f.frame_type == 176) CHECK_EQ(f.payload_len, sizeof plumframe_fixture::kPyPlumIoDeviceAvailablePayload);
        if (f.frame_type == 192) CHECK_EQ(f.payload_len, sizeof plumframe_fixture::kPyPlumIoProgramVersionPayload);
        CHECK(r.client.state() == PollState::Active);
        CHECK(before != PollState::Passive && before != PollState::BlockedEcoNet);
        if (have_tx) CHECK(t - last_tx_t >= kPollTxGapMs);
        if (f.frame_type == 25 || f.frame_type == 85) CHECK(!have_rx || t - last_rx_t >= kPollQuietMs);
        last_tx.assign(buf, buf + n);
        last_tx_t = t;
        have_tx = true;
        // nasza własna ramka nie jest "odebrana" (echo dochodzi osobnym krokiem)
      }
      if (r.client.state() == PollState::BlockedEcoNet) {
        // po blokadzie zero nadawania, niezależnie od dalszych zdarzeń
        uint8_t buf[kPollMaxTxFrame];
        CHECK_EQ(r.client.take_tx(buf, sizeof buf, t + 100000), static_cast<size_t>(0));
        ++blocked_runs;
        break;
      }
    }
    if (run_tx > 0) ++active_tx_runs;
    // licznik klienta zgadza się z tym, co odebrał wywołujący
    CHECK_EQ(r.client.tx_total(), static_cast<uint32_t>(run_tx));
    uint32_t by_type = 0;
    for (size_t i = 0; i < kPollAllowedTypeCount; ++i) by_type += r.client.tx_count(kPollAllowedTypes[i]);
    CHECK_EQ(by_type, r.client.tx_total());
  }
  CHECK(total_tx > 100);       // fuzz faktycznie nadaje (inaczej nic nie sprawdza)
  CHECK(active_tx_runs > 20);
  CHECK(blocked_runs > 20);    // i faktycznie wchodzi w blokadę
}

TEST(poll_fuzz_bez_start_nigdy_nic) {
  Rng rng(7);
  Rig r;
  uint32_t t = 0;
  for (int i = 0; i < 5000; ++i) {
    t += rng.below(500);
    r.rx_frame(0x56, 0x45, rng.below(2) ? 48 : 64, t);
    uint8_t buf[kPollMaxTxFrame];
    CHECK_EQ(r.client.take_tx(buf, sizeof buf, t), static_cast<size_t>(0));
  }
}

int main() { return minitest::run_all(); }

// Dekoder odpowiedzi RegulatorDataSchema (typ 213), wg PyPlumIO 0.7.11:
// structures/regulator_data_schema.py + data_types.py (DATA_TYPES).
//
// Payload: u16 LE liczba bloków N, potem N razy (typ u8, param_id u16 LE).
// Schemat mówi, jak czytać wartości z RegulatorData (typ 8), więc jest kluczowy:
// zły schemat = źle odczytane wszystkie wartości. Dlatego (inaczej niż przy
// SensorData) schemat jest „wszystko albo nic”: przy błędzie wynik jest pusty.
//
// Komponent trzyma SUROWY payload (np. w NVS) i po restarcie ładuje go tą samą
// funkcją, co ramkę z magistrali.
#ifndef PLUMFRAME_REGULATOR_DATA_SCHEMA_H
#define PLUMFRAME_REGULATOR_DATA_SCHEMA_H

#include <cstddef>
#include <cstdint>

namespace plumframe {

// Pojemność schematu (liczba wpisów). Schemat EM350P2 z PyPlumIO ma 40 wpisów;
// ramka ma najwyżej (kMaxFrameSize - 12) / 3 = 329 bloków. Domyślnie 329: żaden
// poprawny schemat z jednej ramki nie przepełni (liczności schematów większych
// sterowników nie znamy; ok. 6,5 kB RAM razem z RegulatorData, ESP32-S3 to udźwignie). Nadpisanie: -DPLUMFRAME_MAX_SCHEMA_ENTRIES=N (1..65535).
// Większy schemat nie jest cięty po cichu: dekoder zwraca SchemaStatus::Overflow.
#ifndef PLUMFRAME_MAX_SCHEMA_ENTRIES
#define PLUMFRAME_MAX_SCHEMA_ENTRIES 329
#endif
static_assert(PLUMFRAME_MAX_SCHEMA_ENTRIES >= 1 && PLUMFRAME_MAX_SCHEMA_ENTRIES <= 65535,
              "PLUMFRAME_MAX_SCHEMA_ENTRIES poza zakresem 1..65535");
constexpr size_t kMaxSchemaEntries = PLUMFRAME_MAX_SCHEMA_ENTRIES;

// Identyfikatory typów w schemacie = indeksy DATA_TYPES z PyPlumIO.
enum DataType : uint8_t {
  kTypeUndefined = 0,   // brak danych (wartość None, rozmiar 0)
  kTypeSignedChar = 1,
  kTypeShort = 2,
  kTypeInt = 3,
  kTypeUnsignedChar = 4,
  kTypeUnsignedShort = 5,
  kTypeUnsignedInt = 6,
  kTypeFloat = 7,
  kTypeUndefined2 = 8,  // drugi Undefined
  kTypeDouble = 9,
  kTypeBitArray = 10,   // kolejne bity bajtu
  kTypeString = 11,     // zakończony zerem
  kTypeString2 = 12,
  kTypeInt64 = 13,
  kTypeUInt64 = 14,
  kTypeIPv4 = 15,
  kTypeIPv6 = 16,
};
constexpr uint8_t kDataTypeCount = 17;

// Nazwa klasy PyPlumIO ("UnsignedChar", "BitArray", ...) albo nullptr dla typu >= 17.
const char* data_type_name(uint8_t type);

struct SchemaEntry {
  uint16_t param_id = 0;
  uint8_t type = 0;  // DataType
};

enum class SchemaStatus : uint8_t {
  Ok,         // schemat wczytany (może mieć 0 wpisów)
  Truncated,  // payload krótszy niż wynika z liczby bloków
  Overflow,   // liczba bloków > kMaxSchemaEntries
  BadType,    // typ >= kDataTypeCount (PyPlumIO: IndexError)
};
const char* schema_status_name(SchemaStatus s);

struct RegulatorDataSchema {
  uint16_t count = 0;     // liczba wpisów w `entries`
  uint16_t declared = 0;  // liczba bloków zapisana w payloadzie (przy błędzie: diagnostyka)
  SchemaEntry entries[kMaxSchemaEntries];

  size_t size() const { return count; }
  bool empty() const { return count == 0; }
  void clear() {
    count = 0;
    declared = 0;
  }
};

// Dekoduje payload ramki typu 213 do *out (zawsze go nadpisuje: przy błędzie jest
// pusty). Zero bloków to Ok z count == 0 (PyPlumIO też nie ustawia wtedy schematu).
// Kolejność kontroli: długość nagłówka, niekompletne bloki (Truncated), pojemność
// (Overflow), typy (BadType). Nadmiarowe bajty na końcu są ignorowane.
SchemaStatus decode_regulator_data_schema(const uint8_t* payload, size_t len, RegulatorDataSchema* out);

// Tak jak EcoMAX w PyPlumIO: schemat z ramki zastępuje *current tylko wtedy, gdy
// wczytał się poprawnie i ma wpisy; w przeciwnym razie *current zostaje.
// Używa tymczasowej struktury na stosie (sizeof(RegulatorDataSchema)).
SchemaStatus update_regulator_data_schema(RegulatorDataSchema* current, const uint8_t* payload, size_t len);

}  // namespace plumframe

#endif

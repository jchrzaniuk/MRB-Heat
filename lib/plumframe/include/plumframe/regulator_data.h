// Dekoder wiadomości RegulatorData (typ 8), wg PyPlumIO 0.7.11:
// structures/regulator_data.py (wersja regdata "1.0") + FrameVersionsStructure.
//
// Układ payloadu: 2 bajty (pomijane), wersja (bajt 2 = minor, bajt 3 = major),
// przy wersji 1.0: tabela frame_versions (od bajtu 4), potem wartości w kolejności
// schematu (RegulatorDataSchema). Schemat musi pochodzić z wcześniejszej ramki 213.
//
// Reguły odczytu wartości jak w PyPlumIO:
//  * BitArray: kolejne bity jednego bajtu (bit 0 pierwszy); bajt przesuwa się po
//    bicie 7. Gdy po serii bitów (niepełnej) przychodzi inny typ, jeden bajt
//    jest pomijany.
//  * Liczby w little-endian; Float = IEEE binary32, Double = binary64.
//  * String (11, 12) i IPv4/IPv6 są poprawnie przeskakiwane, ale ich wartość nie
//    jest zwracana (RegValueKind::Unhandled). Undefined (0, 8): wartość None.
//
// Defensywnie: urwany payload to prefiks wartości + complete == false (PyPlumIO
// odrzuca wtedy całą ramkę FrameDataError).
#ifndef PLUMFRAME_REGULATOR_DATA_H
#define PLUMFRAME_REGULATOR_DATA_H

#include <cstddef>
#include <cstdint>

#include "plumframe/frame_versions.h"
#include "plumframe/regulator_data_schema.h"

namespace plumframe {

enum class RegValueKind : uint8_t {
  None,       // Undefined (PyPlumIO: None)
  Unsigned,   // u (UnsignedChar/Short/Int, UInt64)
  Signed,     // i (SignedChar, Short, Int, Int64)
  Float,      // f (Float i Double; Float rozszerzony do double bez zmiany wartości)
  Bool,       // b (bit z BitArray)
  Unhandled,  // String/IPv4/IPv6: przeskoczone, wartość pominięta
};

struct RegValue {
  RegValueKind kind = RegValueKind::None;
  uint8_t type = 0;        // DataType z wpisu schematu
  uint16_t param_id = 0;   // z wpisu schematu (wartość jest samoopisująca)
  union {
    uint64_t u;
    int64_t i;
    double f;
    bool b;
  };
  RegValue() : u(0) {}
};

struct RegulatorData {
  bool complete = false;  // true = wszystko, co PyPlumIO by zdekodowało, zdekodowano bez braku bajtów

  bool version_present = false;     // payload miał >= 4 bajty
  uint8_t version_major = 0;        // bajt 3
  uint8_t version_minor = 0;        // bajt 2
  bool version_supported = false;   // wersja == 1.0; inna: nic poza wersją (jak PyPlumIO)

  bool frame_versions_present = false;
  uint8_t frame_versions_count = 0;
  uint8_t frame_versions_dropped = 0;  // wpisy pominięte, bo tablica pełna
  FrameVersionEntry frame_versions[kMaxFrameVersions];

  bool schema_missing = false;  // wersja 1.0, ale brak schematu: wartości nie dekodowane
  bool values_present = false;  // schemat był i dotarliśmy do wartości
  uint16_t values_count = 0;    // zdekodowane wartości (prefiks schematu; = schemat.count gdy complete)
  RegValue values[kMaxSchemaEntries];  // values[i] opisuje schema.entries[i]

  // Stan początkowy bez zerowania tablicy wartości (decode_regulator_data tego używa,
  // by nie budować na stosie tymczasowego, kilkukilobajtowego obiektu).
  void reset() {
    complete = false;
    version_present = version_supported = false;
    version_major = version_minor = 0;
    frame_versions_present = false;
    frame_versions_count = frame_versions_dropped = 0;
    schema_missing = values_present = false;
    values_count = 0;
  }
};

// Dekoduje payload ramki typu 8. `schema` może być nullptr albo pusty (wtedy
// schema_missing). Schemat musi pozostać niezmieniony, dopóki czytasz `values`.
// Zwraca out->complete.
bool decode_regulator_data(const uint8_t* payload, size_t len, const RegulatorDataSchema* schema,
                           RegulatorData* out);

}  // namespace plumframe

#endif

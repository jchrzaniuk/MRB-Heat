cmake_minimum_required(VERSION 3.16)
project(atmosframe VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(PROJECT_IS_TOP_LEVEL)
  option(ATMOSFRAME_BUILD_TESTS "Buduj testy i narzędzia" ON)
else()
  option(ATMOSFRAME_BUILD_TESTS "Buduj testy i narzędzia" OFF)
endif()
option(ATMOSFRAME_SANITIZE "Buduj z -fsanitize=address,undefined" OFF)
set(ATMOSFRAME_PYTHON "${CMAKE_CURRENT_SOURCE_DIR}/../../.venv/bin/python" CACHE FILEPATH
    "Python z py-atmos-serial 61c5e27 (dla celu oracle-check)")

# Ostre flagi dla wszystkich celów tej biblioteki.
set(ATMOSFRAME_FLAGS -Wall -Wextra -Werror -pedantic -fno-exceptions -fno-rtti)
if(ATMOSFRAME_SANITIZE)
  list(APPEND ATMOSFRAME_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all
       -fno-omit-frame-pointer -g)
  set(ATMOSFRAME_LINK_FLAGS -fsanitize=address,undefined)
endif()

add_library(atmosframe STATIC src/frame.cpp src/telemetry.cpp)
target_include_directories(atmosframe PUBLIC include)
target_compile_options(atmosframe PRIVATE ${ATMOSFRAME_FLAGS})
if(ATMOSFRAME_SANITIZE)
  target_link_options(atmosframe PUBLIC ${ATMOSFRAME_LINK_FLAGS})
endif()

if(ATMOSFRAME_BUILD_TESTS)
  enable_testing()

  function(atmosframe_exe name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE atmosframe)
    target_compile_options(${name} PRIVATE ${ATMOSFRAME_FLAGS})
  endfunction()

  atmosframe_exe(atmosframe_dump tools/atmosframe_dump.cpp)
  target_include_directories(atmosframe_dump PRIVATE tools)
  atmosframe_exe(test_unit tests/test_unit.cpp)
  target_include_directories(test_unit PRIVATE tests tools)
  atmosframe_exe(test_telemetry tests/test_telemetry.cpp)
  target_include_directories(test_telemetry PRIVATE tests tools)
  atmosframe_exe(test_fuzz tests/test_fuzz.cpp)
  target_include_directories(test_fuzz PRIVATE tests tools)

  add_test(NAME unit COMMAND test_unit)
  add_test(NAME telemetry COMMAND test_telemetry)
  add_test(NAME fuzz COMMAND test_fuzz)

  # Przypadki wyroczni z tests/fixtures/cases.txt (te same co czyta tools/atmosframe_oracle.py):
  #   stream  NAZWA PLIK -> pełna lista ramek + liczniki z py-atmos-serial
  #   telemetry NAZWA PLIK -> obserwacje dekodera telemetrii dla każdej ramki
  #   telemetry-summary NAZWA PLIK -> tylko liczby i sha256 obserwacji (duży zrzut spoza repo)
  #   summary NAZWA PLIK -> tylko podsumowanie (duży zrzut spoza repo); pominięty, gdy brak pliku
  # Plik expected: tests/expected/NAZWA.expected.json (generuje wyrocznia, commitowany).
  file(STRINGS tests/fixtures/cases.txt ATMOSFRAME_CASES)
  set(ATMOSFRAME_DROP "" CACHE FILEPATH
      "Zrzut stim_session_bus_raw.bin (release atmosnet-lab-drop-20261204 py-atmos-serial); pusty = test pominięty")
  foreach(line IN LISTS ATMOSFRAME_CASES)
    string(STRIP "${line}" line)
    if(line STREQUAL "" OR line MATCHES "^#")
      continue()
    endif()
    string(REGEX REPLACE "[ \t]+" ";" parts "${line}")
    list(GET parts 0 kind)
    list(GET parts 1 name)
    list(GET parts 2 input)
    set(expected "${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/${name}.expected.json")
    if(input STREQUAL "@DROP@")
      if(ATMOSFRAME_DROP STREQUAL "")
        message(STATUS "atmosframe: pomijam test oracle_${name}: nie podano -DATMOSFRAME_DROP")
        continue()
      endif()
      set(input "${ATMOSFRAME_DROP}")
    endif()
    get_filename_component(input_abs "${input}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    if(kind MATCHES "summary$" AND NOT EXISTS "${input_abs}")
      message(STATUS "atmosframe: pomijam test oracle_${name}: brak ${input_abs}")
      continue()
    endif()
    foreach(chunk 0 1 7 333)
      add_test(NAME oracle_${name}_chunk${chunk}
               COMMAND atmosframe_dump ${kind} "${input_abs}" --chunk ${chunk} --check "${expected}")
    endforeach()
  endforeach()

  # Czy expected są aktualne względem py-atmos-serial i fixtures (wymaga Pythona z py-atmos-serial).
  add_custom_target(oracle-check
    COMMAND "${CMAKE_COMMAND}" -E env "ATMOSFRAME_DROP=${ATMOSFRAME_DROP}"
            "${ATMOSFRAME_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/atmosframe_oracle.py" --check
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Sprawdzam, czy tests/expected zgadza się z wyrocznią py-atmos-serial"
    VERBATIM)
  add_custom_target(oracle-update
    COMMAND "${CMAKE_COMMAND}" -E env "ATMOSFRAME_DROP=${ATMOSFRAME_DROP}"
            "${ATMOSFRAME_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/atmosframe_oracle.py" --update
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Regeneruję tests/expected wyrocznią py-atmos-serial"
    VERBATIM)
endif()

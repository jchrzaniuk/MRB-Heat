cmake_minimum_required(VERSION 3.16)
project(plumframe VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(PROJECT_IS_TOP_LEVEL)
  option(PLUMFRAME_BUILD_TESTS "Buduj testy i narzędzia" ON)
else()
  option(PLUMFRAME_BUILD_TESTS "Buduj testy i narzędzia" OFF)
endif()
option(PLUMFRAME_SANITIZE "Buduj z -fsanitize=address,undefined" OFF)
set(PLUMFRAME_PYTHON "${CMAKE_CURRENT_SOURCE_DIR}/../../.venv/bin/python" CACHE FILEPATH
    "Python z PyPlumIO 0.7.11 (dla celu oracle-check)")

# Ostre flagi dla wszystkich celów tej biblioteki.
set(PLUMFRAME_FLAGS -Wall -Wextra -Werror -pedantic -fno-exceptions -fno-rtti)
if(PLUMFRAME_SANITIZE)
  list(APPEND PLUMFRAME_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all
       -fno-omit-frame-pointer -g)
  set(PLUMFRAME_LINK_FLAGS -fsanitize=address,undefined)
endif()

add_library(plumframe STATIC
  src/frame.cpp
  src/frame_types.cpp
  src/frame_versions.cpp
  src/dump.cpp
  src/program_version.cpp
  src/sensor_data.cpp
  src/regulator_data_schema.cpp
  src/regulator_data.cpp
  src/read_only_client.cpp)
target_include_directories(plumframe PUBLIC include)
target_compile_options(plumframe PRIVATE ${PLUMFRAME_FLAGS})
if(PLUMFRAME_SANITIZE)
  target_link_options(plumframe PUBLIC ${PLUMFRAME_LINK_FLAGS})
endif()

if(PLUMFRAME_BUILD_TESTS)
  enable_testing()

  function(plumframe_exe name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE plumframe)
    target_compile_options(${name} PRIVATE ${PLUMFRAME_FLAGS})
  endfunction()

  plumframe_exe(plumframe_dump tools/plumframe_dump.cpp)
  target_include_directories(plumframe_dump PRIVATE tools)
  plumframe_exe(test_unit tests/test_unit.cpp)
  target_include_directories(test_unit PRIVATE tests tools)
  plumframe_exe(test_fuzz tests/test_fuzz.cpp)
  target_include_directories(test_fuzz PRIVATE tests tools)

  plumframe_exe(test_poll tests/test_poll.cpp)
  target_include_directories(test_poll PRIVATE tests tools)

  add_test(NAME unit COMMAND test_unit)
  add_test(NAME poll COMMAND test_poll)
  add_test(NAME fuzz COMMAND test_fuzz)

  # Przypadki wyroczni z tests/fixtures/cases.txt (te same co czyta tools/plumframe_oracle.py):
  #   stream NAZWA PLIK            -> strumień bajtów + liczniki z plum_sim.FrameParser
  #   cases  NAZWA PLIK RODZAJ [SCHEMAT_JSON] -> wektory payloadów (sensor|version|regdata_schema|regdata)
  # Plik expected: tests/expected/NAZWA.expected.json (generuje wyrocznia, commitowany).
  file(STRINGS tests/fixtures/cases.txt PLUMFRAME_CASES)
  foreach(line IN LISTS PLUMFRAME_CASES)
    string(STRIP "${line}" line)
    if(line STREQUAL "" OR line MATCHES "^#")
      continue()
    endif()
    string(REGEX REPLACE "[ \t]+" ";" parts "${line}")
    list(GET parts 0 kind)
    list(GET parts 1 name)
    list(GET parts 2 input)
    set(expected "${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/${name}.expected.json")
    if(kind STREQUAL "stream")
      foreach(chunk 0 1 7 333)
        add_test(NAME oracle_${name}_chunk${chunk}
                 COMMAND plumframe_dump stream "${CMAKE_CURRENT_SOURCE_DIR}/tests/${input}"
                         --chunk ${chunk} --check "${expected}")
      endforeach()
    elseif(kind STREQUAL "cases")
      add_test(NAME oracle_${name} COMMAND plumframe_dump cases "${expected}" --check)
    endif()
  endforeach()

  # Czy expected są aktualne względem PyPlumIO i fixtures (wymaga Pythona z PyPlumIO).
  add_custom_target(oracle-check
    COMMAND "${PLUMFRAME_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/plumframe_oracle.py" --check
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Sprawdzam, czy tests/expected zgadza się z wyrocznią PyPlumIO"
    VERBATIM)
  add_custom_target(oracle-update
    COMMAND "${PLUMFRAME_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/plumframe_oracle.py" --update
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Regeneruję tests/expected wyrocznią PyPlumIO"
    VERBATIM)
endif()

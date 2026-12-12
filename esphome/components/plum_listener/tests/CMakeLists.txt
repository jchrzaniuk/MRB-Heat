# Testy hosta logiki komponentu plum_listener (plum_core, bez ESPHome).
#   cmake -S esphome/components/plum_listener/tests -B esphome/components/plum_listener/tests/build
#   cmake --build esphome/components/plum_listener/tests/build && ctest --test-dir esphome/components/plum_listener/tests/build
#   z sanitizerami: dodaj -DPLUMFRAME_SANITIZE=ON
cmake_minimum_required(VERSION 3.16)
project(plum_listener_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# lib/plumframe jest jedynym źródłem dekodera (cel `plumframe`, opcja PLUMFRAME_SANITIZE stamtąd).
set(PLUMFRAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../lib/plumframe")
add_subdirectory("${PLUMFRAME_DIR}" plumframe)

set(PLUM_FLAGS -Wall -Wextra -Werror -pedantic -fno-exceptions -fno-rtti)
if(PLUMFRAME_SANITIZE)
  list(APPEND PLUM_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
endif()

enable_testing()
add_library(plum_core STATIC ../plum_core.cpp)
target_include_directories(plum_core PUBLIC ..)
target_link_libraries(plum_core PUBLIC plumframe)
target_compile_options(plum_core PRIVATE ${PLUM_FLAGS})

add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE plum_core)
target_include_directories(test_core PRIVATE "${PLUMFRAME_DIR}/tests" "${PLUMFRAME_DIR}/tools")
target_compile_options(test_core PRIVATE ${PLUM_FLAGS})
target_compile_definitions(test_core PRIVATE PLUMFRAME_TESTS_DIR="${PLUMFRAME_DIR}/tests")
add_test(NAME plum_core COMMAND test_core)

# Harness TCP: plum_core + klient odpytywania, połączone z tools/plum_sim.py (koniec do końca).
# Test pomija się, gdy nie ma POSIX-owych gniazd (Windows) albo python3.
if(UNIX)
  find_program(PLUM_PYTHON3 python3)
  if(PLUM_PYTHON3)
    add_executable(poll_harness poll_harness.cpp)
    target_link_libraries(poll_harness PRIVATE plum_core)
    target_compile_options(poll_harness PRIVATE ${PLUM_FLAGS})
    add_test(NAME poll_e2e_emulator
             COMMAND "${PLUM_PYTHON3}" -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/test_poll_e2e.py")
    set_tests_properties(poll_e2e_emulator PROPERTIES
      ENVIRONMENT "PLUM_POLL_HARNESS=$<TARGET_FILE:poll_harness>"
      TIMEOUT 120)
  endif()
endif()

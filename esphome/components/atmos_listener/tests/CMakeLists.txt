# Testy hosta logiki komponentu atmos_listener (atmos_core, bez ESPHome).
#   cmake -S esphome/components/atmos_listener/tests -B <katalog-builda>
#   cmake --build <katalog-builda> && ctest --test-dir <katalog-builda>
#   z sanitizerami: dodaj -DATMOSFRAME_SANITIZE=ON
cmake_minimum_required(VERSION 3.16)
project(atmos_listener_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# lib/atmosframe jest jedynym źródłem ramek i dekoderów (cel `atmosframe`, opcja ATMOSFRAME_SANITIZE stamtąd).
set(ATMOSFRAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../lib/atmosframe")
add_subdirectory("${ATMOSFRAME_DIR}" atmosframe)

set(ATMOS_FLAGS -Wall -Wextra -Werror -pedantic -fno-exceptions -fno-rtti)
if(ATMOSFRAME_SANITIZE)
  list(APPEND ATMOS_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
endif()

enable_testing()
add_library(atmos_core STATIC ../atmos_core.cpp)
target_include_directories(atmos_core PUBLIC ..)
target_link_libraries(atmos_core PUBLIC atmosframe)
target_compile_options(atmos_core PRIVATE ${ATMOS_FLAGS})

add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE atmos_core)
target_include_directories(test_core PRIVATE "${ATMOSFRAME_DIR}/tests")
target_compile_options(test_core PRIVATE ${ATMOS_FLAGS})
target_compile_definitions(test_core PRIVATE ATMOSFRAME_FIXTURES_DIR="${ATMOSFRAME_DIR}/tests/fixtures")
add_test(NAME atmos_core COMMAND test_core)

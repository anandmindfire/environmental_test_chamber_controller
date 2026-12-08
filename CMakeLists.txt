# =============================================================================
# Environmental Test Chamber Controller — build
#
#   cmake -S . -B build -G Ninja [-DENABLE_ASAN=ON]
#   cmake --build build && ctest --test-dir build --output-on-failure
#
# Targets
#   chamber_common   static lib  protocol, serial port, I2C bus, GPIO fake
#                                (shared by the app AND the simulator)
#   chamber_app      static lib  everything in app/ except main.cpp, so the
#                                unit tests can link the real code
#   chamberctl       the controller console app
#   chamber-sim      the hardware simulator
#   plc-sim          the Modbus/TCP facility PLC simulator
#   unit_tests       GoogleTest suite
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(chamber CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)          # for clangd / IntelliSense
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

option(ENABLE_ASAN "Build with AddressSanitizer" OFF)
if(ENABLE_ASAN)
  add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address)
endif()
add_compile_options(-Wall -Wextra)

find_package(Threads REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(spdlog REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(MODBUS REQUIRED IMPORTED_TARGET libmodbus)

# --- shared code ---------------------------------------------------------------
add_library(chamber_common STATIC
  common/Protocol.cpp
  common/SerialPort.cpp
  common/I2cBus.cpp
  common/FakeGpio.cpp)
target_include_directories(chamber_common PUBLIC common)

# --- simulator -------------------------------------------------------------------
add_executable(chamber-sim simulator/main.cpp simulator/thermal_model.cpp)
target_link_libraries(chamber-sim PRIVATE chamber_common Threads::Threads)

add_executable(plc-sim simulator/plc_sim.cpp)
target_link_libraries(plc-sim PRIVATE PkgConfig::MODBUS)

# --- application -----------------------------------------------------------------
file(GLOB APP_SRC CONFIGURE_DEPENDS
  app/core/*.cpp app/devices/*.cpp app/storage/*.cpp app/cli/*.cpp)
add_library(chamber_app STATIC ${APP_SRC})
target_link_libraries(chamber_app PUBLIC
  chamber_common nlohmann_json::nlohmann_json spdlog::spdlog SQLite::SQLite3
  PkgConfig::MODBUS Threads::Threads)

# Real GPIO only on Linux with libgpiod (v1 or v2). Without it, only the
# file:/ fake is available — the rest of the app is identical.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_compile_definitions(chamber_app PUBLIC HAVE_LINUX_HW=1)
  pkg_check_modules(GPIOD IMPORTED_TARGET libgpiod)
  if(GPIOD_FOUND)
    target_compile_definitions(chamber_app PUBLIC HAVE_LIBGPIOD=1)
    if(GPIOD_VERSION VERSION_GREATER_EQUAL 2.0)
      target_compile_definitions(chamber_app PUBLIC GPIOD_V2=1)
    endif()
    target_link_libraries(chamber_app PUBLIC PkgConfig::GPIOD)
    message(STATUS "libgpiod ${GPIOD_VERSION}: real GPIO enabled")
  else()
    message(STATUS "libgpiod not found: GPIO uses the file fake only")
  endif()
endif()

add_executable(chamberctl app/main.cpp)
target_link_libraries(chamberctl PRIVATE chamber_app)

# --- tests ------------------------------------------------------------------------
option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS)
  find_package(GTest REQUIRED)
  enable_testing()
  file(GLOB TEST_SRC CONFIGURE_DEPENDS tests/*.cpp)
  add_executable(unit_tests ${TEST_SRC} simulator/thermal_model.cpp)
  target_include_directories(unit_tests PRIVATE simulator)
  target_link_libraries(unit_tests PRIVATE chamber_app GTest::gtest_main)
  target_compile_definitions(unit_tests PRIVATE PROFILES_DIR="${CMAKE_SOURCE_DIR}/profiles")
  include(GoogleTest)
  gtest_discover_tests(unit_tests)
endif()

cmake_minimum_required(VERSION 3.18)
project(brmesh_hub_linux LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "The CMake target needs Linux. Use PlatformIO for ESP32.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)
include(FetchContent)
find_package(Threads REQUIRED)
FetchContent_Declare(arduinojson GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
  GIT_TAG 733bc4ee82630c88c0a619a883cd3a206efae977 SOURCE_SUBDIR not-built)
FetchContent_Declare(httplib GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
  GIT_TAG 22a57ffeba9f319d529ae8a1380773eaee591678 SOURCE_SUBDIR not-built)
FetchContent_MakeAvailable(arduinojson httplib)
find_path(MOSQUITTO_INCLUDE_DIR mosquitto.h)
find_library(MOSQUITTO_LIBRARY mosquitto)
if(NOT MOSQUITTO_INCLUDE_DIR OR NOT MOSQUITTO_LIBRARY)
  message(FATAL_ERROR "Install libmosquitto-dev (or set MOSQUITTO_INCLUDE_DIR and MOSQUITTO_LIBRARY)")
endif()
add_executable(brmesh-hub-linux linux/main.cpp linux/WebLinux.cpp linux/Preferences.cpp
  linux/MeshRadioLinux.cpp linux/MqttTransport.cpp linux/LinuxWake.cpp
  src/Fastcon.cpp src/MeshHub.cpp src/MeshWeb.cpp src/MeshApi.cpp src/MeshMqtt.cpp)
target_compile_definitions(brmesh-hub-linux PRIVATE BRMESH_LINUX ARDUINOJSON_ENABLE_ARDUINO_STRING=1)
target_include_directories(brmesh-hub-linux PRIVATE linux/include src lib/BaseCore/src)
target_include_directories(brmesh-hub-linux SYSTEM PRIVATE
  "${arduinojson_SOURCE_DIR}/src" "${httplib_SOURCE_DIR}" "${MOSQUITTO_INCLUDE_DIR}")
target_link_libraries(brmesh-hub-linux PRIVATE "${MOSQUITTO_LIBRARY}" Threads::Threads)
# Let the linker drop unused code from the header-only libraries.
target_compile_options(brmesh-hub-linux PRIVATE -ffunction-sections -fdata-sections)
target_link_options(brmesh-hub-linux PRIVATE -Wl,--gc-sections -Wl,--as-needed)

# The web server uses 64-bit atomics. On some 32-bit ARM builds (including
# the original Pi Zero W), the compiler emits an external libatomic call.
include(CheckCXXSourceCompiles)
include(CMakePushCheckState)
cmake_push_check_state(RESET)
set(brmesh_atomic_probe [[
#include <atomic>
#include <cstdint>
volatile std::atomic<std::uint64_t> counter{0};
int main() { return counter.load(std::memory_order_relaxed) != 0; }
]])
check_cxx_source_compiles("${brmesh_atomic_probe}" BRMESH_ATOMIC64_BUILTIN)
if(NOT BRMESH_ATOMIC64_BUILTIN)
  set(CMAKE_REQUIRED_LIBRARIES atomic)
  check_cxx_source_compiles("${brmesh_atomic_probe}" BRMESH_ATOMIC64_LIBATOMIC)
  if(NOT BRMESH_ATOMIC64_LIBATOMIC)
    message(FATAL_ERROR "The Linux hub needs a toolchain with 64-bit atomics or libatomic.")
  endif()
  target_link_libraries(brmesh-hub-linux PRIVATE atomic)
endif()
cmake_pop_check_state()

if(BUILD_TESTING)
  target_compile_definitions(brmesh-hub-linux PRIVATE BRMESH_ENABLE_TEST_RADIO)
  add_executable(fastcon-selftest tools/fastcon_selftest.cpp src/Fastcon.cpp)
  target_include_directories(fastcon-selftest PRIVATE src)
  add_test(NAME fastcon COMMAND fastcon-selftest)
  add_executable(hci-deadline-selftest linux/test_hci_deadline.cpp)
  add_test(NAME hci-deadline COMMAND hci-deadline-selftest)
  add_executable(hci-filter-selftest linux/test_hci_filter.cpp)
  add_test(NAME hci-filter COMMAND hci-filter-selftest)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME linux-hub COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/linux/test_hub.py"
      "$<TARGET_FILE:brmesh-hub-linux>")
    find_program(BRMESH_MOSQUITTO mosquitto)
    find_program(BRMESH_MOSQUITTO_PUB mosquitto_pub)
    find_program(BRMESH_MOSQUITTO_SUB mosquitto_sub)
    if(BRMESH_MOSQUITTO AND BRMESH_MOSQUITTO_PUB AND BRMESH_MOSQUITTO_SUB)
      add_library(mqtt-test-dns SHARED linux/test_mqtt_dns.cpp)
      target_link_libraries(mqtt-test-dns PRIVATE ${CMAKE_DL_LIBS})
      add_test(NAME linux-mqtt COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/linux/test_mqtt.py"
        "$<TARGET_FILE:brmesh-hub-linux>" "${BRMESH_MOSQUITTO}" "${BRMESH_MOSQUITTO_PUB}"
        "${BRMESH_MOSQUITTO_SUB}" "$<TARGET_FILE:mqtt-test-dns>")
      add_test(NAME linux-wake COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/linux/test_wake.py"
        "$<TARGET_FILE:brmesh-hub-linux>" "${BRMESH_MOSQUITTO}" "${BRMESH_MOSQUITTO_PUB}" "${BRMESH_MOSQUITTO_SUB}")
    endif()
  endif()
endif()

# Scene editor and playback
target_sources(brmesh-hub-linux PRIVATE src/MeshScenes.cpp)

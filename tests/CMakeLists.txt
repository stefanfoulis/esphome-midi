cmake_minimum_required(VERSION 3.14)
project(midi_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.tar.gz
  URL_HASH SHA256=8ad598c73ad796e0d8280b082cebd82a630d73e73cd3c70057938a6501bba5d7
  DOWNLOAD_EXTRACT_TIMESTAMP ON
)
# Prevent overriding the parent project's compiler/linker settings on Windows
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# Component source under test (compiled as a standalone library, no ESPHome
# runtime — stubs for ESPHome headers are provided below).
set(COMPONENT_SRC
  ${CMAKE_SOURCE_DIR}/../components/midi/midi_parser.cpp
  ${CMAKE_SOURCE_DIR}/../components/midi/midi_output.cpp
)

add_library(midi_component STATIC ${COMPONENT_SRC})
target_include_directories(midi_component PUBLIC
  ${CMAKE_SOURCE_DIR}/../components/midi
  ${CMAKE_SOURCE_DIR}/stubs          # lightweight ESPHome header stubs
)

# ---- Test executables -------------------------------------------------------
enable_testing()

add_executable(test_midi_parser test_midi_parser.cpp)
target_link_libraries(test_midi_parser midi_component GTest::gtest_main)

add_executable(test_midi_output test_midi_output.cpp)
target_link_libraries(test_midi_output midi_component GTest::gtest_main)

add_executable(test_publish_throttle test_publish_throttle.cpp)
target_link_libraries(test_publish_throttle midi_component GTest::gtest_main)

add_executable(test_sync_engine test_sync_engine.cpp)
target_link_libraries(test_sync_engine midi_component GTest::gtest_main)

add_executable(test_group_membership test_group_membership.cpp)
target_link_libraries(test_group_membership midi_component GTest::gtest_main)

add_executable(test_echo_probe test_echo_probe.cpp)
target_link_libraries(test_echo_probe midi_component GTest::gtest_main)

add_executable(test_action_check test_action_check.cpp)
target_link_libraries(test_action_check midi_component GTest::gtest_main)

add_executable(test_bcl_layout test_bcl_layout.cpp)
target_link_libraries(test_bcl_layout midi_component GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(test_midi_parser)
gtest_discover_tests(test_midi_output)
gtest_discover_tests(test_publish_throttle)
gtest_discover_tests(test_sync_engine)
gtest_discover_tests(test_group_membership)
gtest_discover_tests(test_echo_probe)
gtest_discover_tests(test_action_check)
gtest_discover_tests(test_bcl_layout)

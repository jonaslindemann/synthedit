cmake_minimum_required(VERSION 3.22)
project(synthcore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Dependencies come from vcpkg (see vcpkg.json and CMakePresets.json).
find_package(nlohmann_json 3.11 CONFIG REQUIRED)

add_executable(test_tx81z test_tx81z.cpp)
target_link_libraries(test_tx81z PRIVATE nlohmann_json::nlohmann_json)

add_executable(test_midi_session test_midi_session.cpp)
target_link_libraries(test_midi_session PRIVATE nlohmann_json::nlohmann_json)

# The command-line tool is Windows-only for now.
if(WIN32)
  find_package(libremidi CONFIG REQUIRED)

  add_executable(tx81z_cli tx81z_cli.cpp)
  target_link_libraries(tx81z_cli PRIVATE nlohmann_json::nlohmann_json libremidi)
  target_compile_definitions(tx81z_cli PRIVATE TX81Z_JSON="${CMAKE_SOURCE_DIR}/tx81z.json")
endif()

enable_testing()
add_test(NAME tx81z COMMAND test_tx81z ${CMAKE_SOURCE_DIR}/tx81z.json)
add_test(NAME midi_session COMMAND test_midi_session ${CMAKE_SOURCE_DIR}/tx81z.json)

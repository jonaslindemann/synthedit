cmake_minimum_required(VERSION 3.22)
project(synthcore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
  include(FetchContent)
  FetchContent_Declare(json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
  FetchContent_MakeAvailable(json)
endif()

add_executable(test_tx81z test_tx81z.cpp)
target_link_libraries(test_tx81z PRIVATE nlohmann_json::nlohmann_json)

add_executable(test_midi_session test_midi_session.cpp)
target_link_libraries(test_midi_session PRIVATE nlohmann_json::nlohmann_json)

# The command-line tool is Windows-only for now and uses just the WinMM backend;
# the other Windows backends download extra SDK packages.
if(WIN32)
  include(FetchContent)
  foreach(backend WINMIDI WINUWP KDMAPI NETWORK KEYBOARD JACK PIPEWIRE)
    set(LIBREMIDI_NO_${backend} ON CACHE BOOL "" FORCE)
  endforeach()
  # v5.4.3 does not compile with MSVC 14.52; this later commit fixes that.
  FetchContent_Declare(libremidi
    URL https://github.com/celtera/libremidi/archive/1f62921ad06ea7cde180d3dd392d24e6b3e07627.tar.gz)
  FetchContent_MakeAvailable(libremidi)

  add_executable(tx81z_cli tx81z_cli.cpp)
  target_link_libraries(tx81z_cli PRIVATE nlohmann_json::nlohmann_json libremidi)
  target_compile_definitions(tx81z_cli PRIVATE TX81Z_JSON="${CMAKE_SOURCE_DIR}/tx81z.json")
endif()

enable_testing()
add_test(NAME tx81z COMMAND test_tx81z ${CMAKE_SOURCE_DIR}/tx81z.json)
add_test(NAME midi_session COMMAND test_midi_session ${CMAKE_SOURCE_DIR}/tx81z.json)

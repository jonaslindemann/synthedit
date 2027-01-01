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

# The Qt user interface. Qt is not taken from vcpkg: point SYNTHEDIT_QT_DIR at an
# installation, or leave it empty to search the usual places (CMAKE_PREFIX_PATH,
# Qt6_DIR). Without Qt, everything else still builds.
option(SYNTHEDIT_BUILD_UI "Build the Qt user interface if Qt is found" ON)
set(SYNTHEDIT_QT_DIR "$ENV{SYNTHEDIT_QT_DIR}" CACHE PATH
  "Qt 6 installation to use, e.g. C:/Qt/6.12.1/msvc2022_64")
if(SYNTHEDIT_BUILD_UI)
  if(SYNTHEDIT_QT_DIR)
    # Look only there, and again whenever the setting changes.
    if(NOT SYNTHEDIT_QT_DIR STREQUAL "${SYNTHEDIT_QT_DIR_USED}")
      get_cmake_property(cached CACHE_VARIABLES)
      list(FILTER cached INCLUDE REGEX "^Qt6.*_DIR$")
      foreach(variable IN LISTS cached)
        unset(${variable} CACHE)
      endforeach()
      set(SYNTHEDIT_QT_DIR_USED "${SYNTHEDIT_QT_DIR}" CACHE INTERNAL "")
    endif()
    list(PREPEND CMAKE_PREFIX_PATH "${SYNTHEDIT_QT_DIR}")
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Test PATHS "${SYNTHEDIT_QT_DIR}" NO_DEFAULT_PATH)
  else()
    find_package(Qt6 6.5 QUIET COMPONENTS Widgets Test)
  endif()
  if(Qt6_FOUND)
    message(STATUS "Building the UI with Qt ${Qt6_VERSION} from ${Qt6_DIR}")
    add_subdirectory(ui)
  else()
    message(STATUS "Qt 6 not found: skipping the UI (set SYNTHEDIT_QT_DIR to build it)")
  endif()
endif()

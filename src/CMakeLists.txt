# Headers are included relative to this directory, e.g. "core/synthcore.hpp".
add_library(synthcore INTERFACE)
target_include_directories(synthcore INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(synthcore INTERFACE nlohmann_json::nlohmann_json)

# Real MIDI ports, and the programs that use them, are Windows-only for now.
if(WIN32)
  find_package(libremidi CONFIG REQUIRED)
  add_library(synthmidi INTERFACE)
  target_link_libraries(synthmidi INTERFACE synthcore libremidi winmm)
  add_subdirectory(cli)
endif()

if(Qt6_FOUND)
  add_subdirectory(ui)
endif()

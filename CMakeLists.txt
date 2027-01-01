cmake_minimum_required(VERSION 3.20)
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

enable_testing()
add_test(NAME tx81z COMMAND test_tx81z ${CMAKE_SOURCE_DIR}/tx81z.json)

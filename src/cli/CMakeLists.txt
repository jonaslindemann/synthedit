add_executable(tx81z_cli tx81z_cli.cpp)
target_link_libraries(tx81z_cli PRIVATE synthmidi)
target_compile_definitions(tx81z_cli PRIVATE TX81Z_JSON="${PROJECT_SOURCE_DIR}/src/devices/tx81z.json")
set_target_properties(tx81z_cli PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

add_executable(p2k_cli p2k_cli.cpp)
target_link_libraries(p2k_cli PRIVATE synthmidi)
target_compile_definitions(p2k_cli PRIVATE P2K_JSON="${PROJECT_SOURCE_DIR}/src/devices/proteus2000.json")
set_target_properties(p2k_cli PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

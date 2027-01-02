set(device ${PROJECT_SOURCE_DIR}/src/devices/tx81z.json)

foreach(name tx81z midi_session)
  add_executable(test_${name} test_${name}.cpp)
  target_link_libraries(test_${name} PRIVATE synthcore)
  add_test(NAME ${name} COMMAND test_${name} ${device})
endforeach()

add_executable(test_lcxl3 test_lcxl3.cpp)
target_link_libraries(test_lcxl3 PRIVATE synthcore)
add_test(NAME lcxl3 COMMAND test_lcxl3)

add_executable(test_proteus2000 test_proteus2000.cpp)
target_link_libraries(test_proteus2000 PRIVATE synthcore)
add_test(NAME proteus2000 COMMAND test_proteus2000
  ${PROJECT_SOURCE_DIR}/src/devices/proteus2000.json ${CMAKE_CURRENT_SOURCE_DIR}/data/proteus2000_ranges.txt)

if(Qt6_FOUND)
  qt_standard_project_setup()
  foreach(name library ui ui_proteus)
    qt_add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE synthedit_ui Qt6::Test)
    target_compile_definitions(test_${name} PRIVATE TX81Z_JSON="${device}"
      PROTEUS2000_JSON="${PROJECT_SOURCE_DIR}/src/devices/proteus2000.json")
    add_test(NAME ${name} COMMAND test_${name})
    # Uses the Qt installation directly and opens no windows.
    set_tests_properties(${name} PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
      TIMEOUT 300)
  endforeach()
endif()

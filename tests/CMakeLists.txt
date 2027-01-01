set(device ${PROJECT_SOURCE_DIR}/src/devices/tx81z.json)

foreach(name tx81z midi_session)
  add_executable(test_${name} test_${name}.cpp)
  target_link_libraries(test_${name} PRIVATE synthcore)
  add_test(NAME ${name} COMMAND test_${name} ${device})
endforeach()

foreach(name lcxl3 proteus2000)
  add_executable(test_${name} test_${name}.cpp)
  target_link_libraries(test_${name} PRIVATE synthcore)
  add_test(NAME ${name} COMMAND test_${name})
endforeach()

if(Qt6_FOUND)
  qt_standard_project_setup()
  foreach(name library ui)
    qt_add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE synthedit_ui Qt6::Test)
    target_compile_definitions(test_${name} PRIVATE TX81Z_JSON="${device}")
    add_test(NAME ${name} COMMAND test_${name})
    # Uses the Qt installation directly and opens no windows.
    set_tests_properties(${name} PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
      TIMEOUT 300)
  endforeach()
endif()

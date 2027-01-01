set(device ${PROJECT_SOURCE_DIR}/src/devices/tx81z.json)

foreach(name tx81z midi_session)
  add_executable(test_${name} test_${name}.cpp)
  target_link_libraries(test_${name} PRIVATE synthcore)
  add_test(NAME ${name} COMMAND test_${name} ${device})
endforeach()

if(Qt6_FOUND)
  qt_standard_project_setup()
  qt_add_executable(test_ui test_ui.cpp)
  target_link_libraries(test_ui PRIVATE synthedit_ui Qt6::Test)
  target_compile_definitions(test_ui PRIVATE TX81Z_JSON="${device}")
  add_test(NAME ui COMMAND test_ui)
  # Uses the Qt installation directly and opens no windows.
  set_tests_properties(ui PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
    TIMEOUT 60)
endif()

qt_standard_project_setup()

add_library(synthedit_ui STATIC
  main_window.cpp main_window.hpp
  midi_worker.cpp midi_worker.hpp
  note_keyboard.cpp note_keyboard.hpp
  parameter_widget.cpp parameter_widget.hpp
  patch_editor.cpp patch_editor.hpp)
target_include_directories(synthedit_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR})
target_link_libraries(synthedit_ui PUBLIC Qt6::Widgets nlohmann_json::nlohmann_json)

if(WIN32)
  qt_add_executable(synthedit WIN32 main.cpp)
  target_link_libraries(synthedit PRIVATE synthedit_ui libremidi)
  qt_add_resources(synthedit descriptions PREFIX / BASE ${PROJECT_SOURCE_DIR} FILES ${PROJECT_SOURCE_DIR}/tx81z.json)
  set_target_properties(synthedit PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
  # Copy the Qt DLLs next to the program so that it starts by double-clicking.
  add_custom_command(TARGET synthedit POST_BUILD
    COMMAND Qt6::windeployqt --verbose 0 --no-translations --no-compiler-runtime --no-system-d3d-compiler
            --no-opengl-sw $<TARGET_FILE:synthedit>
    VERBATIM)
endif()

qt_add_executable(test_ui test_ui.cpp)
target_link_libraries(test_ui PRIVATE synthedit_ui Qt6::Test)
target_compile_definitions(test_ui PRIVATE TX81Z_JSON="${PROJECT_SOURCE_DIR}/tx81z.json")
add_test(NAME ui COMMAND test_ui)
# Uses the Qt installation directly and opens no windows.
set_tests_properties(ui PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
  ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
  TIMEOUT 60)

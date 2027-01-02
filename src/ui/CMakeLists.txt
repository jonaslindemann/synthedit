qt_standard_project_setup()

add_library(synthedit_ui STATIC
  application.cpp application.hpp
  controller_port.cpp controller_port.hpp
  controllers_page.cpp controllers_page.hpp
  editor_page.cpp editor_page.hpp
  fm_controller.cpp fm_controller.hpp
  fm_page.cpp fm_page.hpp
  fm_views.cpp fm_views.hpp
  knob.cpp knob.hpp
  layer_controller.cpp layer_controller.hpp
  layer_page.cpp layer_page.hpp
  main_window.cpp main_window.hpp
  midi_worker.cpp midi_worker.hpp
  name_picker.cpp name_picker.hpp
  note_keyboard.cpp note_keyboard.hpp
  parameter_widget.cpp parameter_widget.hpp
  patch_editor.cpp patch_editor.hpp
  stage_envelope_view.cpp stage_envelope_view.hpp
  status_label.cpp status_label.hpp
  surface_controller.cpp surface_controller.hpp
  theme.cpp theme.hpp
  voice_library.cpp voice_library.hpp)
target_link_libraries(synthedit_ui PUBLIC Qt6::Widgets Qt6::Sql synthcore)

if(WIN32)
  target_link_libraries(synthedit_ui PRIVATE dwmapi) # rounded menus
  qt_add_executable(synthedit WIN32 main.cpp)
  target_link_libraries(synthedit PRIVATE synthedit_ui synthmidi)
  qt_add_resources(synthedit descriptions PREFIX / BASE ${PROJECT_SOURCE_DIR}/src/devices
    FILES ${PROJECT_SOURCE_DIR}/src/devices/tx81z.json ${PROJECT_SOURCE_DIR}/src/devices/proteus2000.json)
  set_target_properties(synthedit PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
  # Copy the Qt DLLs next to the program so that it starts by double-clicking.
  add_custom_command(TARGET synthedit POST_BUILD
    COMMAND Qt6::windeployqt --verbose 0 --no-translations --no-compiler-runtime --no-system-d3d-compiler
            --no-opengl-sw $<TARGET_FILE:synthedit>
    VERBATIM)
endif()

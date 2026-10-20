qt_add_executable(compositor
  main.cpp
  MainWindow.cpp
  MainWindow.h
  CanvasView.cpp
  CanvasView.h
  CommandPalette.cpp
  CommandPalette.h
  ShortcutDialog.cpp
  ShortcutDialog.h
  ScrubSpinBox.cpp
  ScrubSpinBox.h
  RawDevelopDialog.cpp
  RawDevelopDialog.h
)

target_link_libraries(compositor PRIVATE comp_core Qt6::Widgets)
set_target_properties(compositor PROPERTIES OUTPUT_NAME "compositor")

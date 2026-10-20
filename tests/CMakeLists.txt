add_executable(core_tests CoreTests.cpp)
target_link_libraries(core_tests PRIVATE comp_core Qt6::Gui)
add_test(NAME core_tests COMMAND core_tests)
set_tests_properties(core_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

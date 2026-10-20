add_executable(make_sample make_sample.cpp)
target_link_libraries(make_sample PRIVATE comp_core Qt6::Gui)

add_executable(make_scenes make_scenes.cpp)
target_link_libraries(make_scenes PRIVATE comp_core Qt6::Gui)

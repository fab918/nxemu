# How the interface reads a controller: presses, the button held for the menu, moves in the library.
add_executable(test_pad_menu pad_menu.cpp)
target_include_directories(test_pad_menu PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_features(test_pad_menu PRIVATE cxx_std_20)
target_link_libraries(test_pad_menu PRIVATE nxemu_test_support)
nxemu_unit_test(test_pad_menu LINUX)

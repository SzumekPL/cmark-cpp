# Uses the installed package the way other projects will. CI: cmake --install, then build and run this.
cmake_minimum_required(VERSION 3.24)
project(cmark_cpp_consumer LANGUAGES CXX)

find_package(cmark_cpp CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE cmark_cpp::cmark_cpp)

enable_testing()
add_test(NAME consumer COMMAND consumer)

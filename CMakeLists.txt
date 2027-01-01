cmake_minimum_required(VERSION 3.24)
project(cmark_cpp LANGUAGES C CXX)

include(GNUInstallDirs)
include(FetchContent)
FetchContent_Declare(cmark
    GIT_REPOSITORY https://github.com/commonmark/cmark.git
    GIT_TAG        0.31.2 # .github/upstream-check.sh reads and bumps this line
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none # only downloads; added below, where EXCLUDE_FROM_ALL can be given
)
FetchContent_MakeAvailable(cmark)

# The static library only. EXCLUDE_FROM_ALL drops the cmark program, the man pages and cmark's install rules (which
# also copy the MSVC runtime): ours below put cmark where it cannot overwrite a system one.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF) # else cmark turns it on in the cache of the whole project
set(CMARK_LIB_FUZZER OFF)
if(CMAKE_BUILD_TYPE)
    add_subdirectory(${cmark_SOURCE_DIR} ${cmark_BINARY_DIR} EXCLUDE_FROM_ALL)
else() # cmark would write Release into the cache of the whole project
    set(CMAKE_BUILD_TYPE Release)
    add_subdirectory(${cmark_SOURCE_DIR} ${cmark_BINARY_DIR} EXCLUDE_FROM_ALL)
    unset(CMAKE_BUILD_TYPE)
endif()
# The same objects as a library of our own: cmark already exports its target, and CMake refuses to generate when a
# target is in two export sets.
add_library(cmark_cpp_c STATIC $<TARGET_OBJECTS:cmark>)
set_target_properties(cmark_cpp_c PROPERTIES LINKER_LANGUAGE C DEBUG_POSTFIX d) # Debug and Release in one prefix
target_compile_definitions(cmark_cpp_c PUBLIC CMARK_STATIC_DEFINE) # else cmark.h looks for a DLL
target_include_directories(cmark_cpp_c PUBLIC
    $<BUILD_INTERFACE:${cmark_SOURCE_DIR}/src>
    $<BUILD_INTERFACE:${cmark_BINARY_DIR}/src> # cmark_export.h, cmark_version.h
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/cmark_cpp>)

# C++17 stand-ins for std::expected and std::span (header-only; the header picks std:: when it can).
# SOURCE_SUBDIR points nowhere on purpose: we only need their headers, not their CMake projects.
FetchContent_Declare(tl_expected
    GIT_REPOSITORY https://github.com/TartanLlama/expected.git
    GIT_TAG        v1.3.1
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_Declare(span_lite
    GIT_REPOSITORY https://github.com/martinmoene/span-lite.git
    GIT_TAG        v0.11.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_MakeAvailable(tl_expected span_lite)

add_library(cmark_cpp INTERFACE)
add_library(cmark_cpp::cmark_cpp ALIAS cmark_cpp) # same name as after find_package
target_include_directories(cmark_cpp INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${tl_expected_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${span_lite_SOURCE_DIR}/include>
    # cmark_cpp/ first: our cmark.h and stand-ins win over other copies in the same prefix
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/cmark_cpp>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(cmark_cpp INTERFACE cmark_cpp_c)
target_compile_features(cmark_cpp INTERFACE cxx_std_17)

# cmake --install, then find_package(cmark_cpp CONFIG) + cmark_cpp::cmark_cpp.
install(FILES include/cmark.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
# cmark's headers, its library and the stand-ins in subdirectories, so they never overwrite another package's copy of
# the same files (a system cmark installs cmark.h too).
install(FILES ${cmark_SOURCE_DIR}/src/cmark.h ${cmark_BINARY_DIR}/src/cmark_export.h ${cmark_BINARY_DIR}/src/cmark_version.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cmark_cpp)
install(FILES ${tl_expected_SOURCE_DIR}/include/tl/expected.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cmark_cpp/tl)
install(FILES ${span_lite_SOURCE_DIR}/include/nonstd/span.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cmark_cpp/nonstd)
install(TARGETS cmark_cpp cmark_cpp_c EXPORT cmark_cpp-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmark_cpp)
install(EXPORT cmark_cpp-targets NAMESPACE cmark_cpp:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cmark_cpp)
install(FILES cmake/cmark_cpp-config.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cmark_cpp)

enable_testing()
add_executable(cmark_test test/cmark_test.cpp)
target_link_libraries(cmark_test PRIVATE cmark_cpp)
target_compile_definitions(cmark_test PRIVATE TESTS="${cmark_SOURCE_DIR}/test")
add_test(NAME cmark_test COMMAND cmark_test)

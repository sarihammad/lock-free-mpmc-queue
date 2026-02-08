cmake_minimum_required(VERSION 3.15)
project(LockFreeMPMCQueue VERSION 1.0.0 LANGUAGES CXX)

# Set C++20 standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler flags
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -DNDEBUG")
set(CMAKE_CXX_FLAGS_DEBUG "-O0 -g3 -Wall -Wextra -Wpedantic")

# Thread support
find_package(Threads REQUIRED)

# Option to enable sanitizers
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)

# Sanitizer flags
if(ENABLE_TSAN)
    message(STATUS "ThreadSanitizer enabled")
    set(SANITIZER_FLAGS "-fsanitize=thread -fno-omit-frame-pointer")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${SANITIZER_FLAGS}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${SANITIZER_FLAGS}")
elseif(ENABLE_ASAN)
    message(STATUS "AddressSanitizer enabled")
    set(SANITIZER_FLAGS "-fsanitize=address -fno-omit-frame-pointer")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${SANITIZER_FLAGS}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${SANITIZER_FLAGS}")
elseif(ENABLE_UBSAN)
    message(STATUS "UndefinedBehaviorSanitizer enabled")
    set(SANITIZER_FLAGS "-fsanitize=undefined -fno-omit-frame-pointer")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${SANITIZER_FLAGS}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${SANITIZER_FLAGS}")
endif()

# Header-only library interface
add_library(mpmc_queue INTERFACE)
target_include_directories(mpmc_queue INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(mpmc_queue INTERFACE cxx_std_20)

# Test suite
add_executable(test_suite test_suite.cpp)
target_link_libraries(test_suite PRIVATE mpmc_queue Threads::Threads)

# Benchmark suite
add_executable(benchmark benchmark.cpp)
target_link_libraries(benchmark PRIVATE mpmc_queue Threads::Threads)

# Example usage
add_executable(example_usage example_usage.cpp)
target_link_libraries(example_usage PRIVATE mpmc_queue Threads::Threads)

# Enable testing
enable_testing()
add_test(NAME test_suite COMMAND test_suite)

# Custom targets for different sanitizers
add_custom_target(test_tsan
    COMMAND ${CMAKE_COMMAND} -DENABLE_TSAN=ON -DCMAKE_BUILD_TYPE=Debug ${CMAKE_SOURCE_DIR}
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target test_suite
    COMMAND ${CMAKE_BINARY_DIR}/test_suite
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running tests with ThreadSanitizer"
)

add_custom_target(test_asan
    COMMAND ${CMAKE_COMMAND} -DENABLE_ASAN=ON -DCMAKE_BUILD_TYPE=Debug ${CMAKE_SOURCE_DIR}
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target test_suite
    COMMAND ${CMAKE_BINARY_DIR}/test_suite
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running tests with AddressSanitizer"
)

# Installation
include(GNUInstallDirs)

install(FILES
    mpmc_queue.hpp
    simd_json_parser.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/lockfree
)

install(TARGETS mpmc_queue
    EXPORT mpmc_queue-targets
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(EXPORT mpmc_queue-targets
    FILE mpmc_queue-targets.cmake
    NAMESPACE lockfree::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mpmc_queue
)

# Package config
include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/mpmc_queue-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/mpmc_queue-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mpmc_queue
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/mpmc_queue-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/mpmc_queue-config.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/mpmc_queue-config-version.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mpmc_queue
)

# Print configuration
message(STATUS "")
message(STATUS "Lock-Free MPMC Queue Configuration:")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++ standard: C++${CMAKE_CXX_STANDARD}")
message(STATUS "  Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Install prefix: ${CMAKE_INSTALL_PREFIX}")
message(STATUS "")

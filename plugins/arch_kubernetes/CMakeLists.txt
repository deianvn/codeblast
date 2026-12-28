cmake_minimum_required(VERSION 3.24)
project(codeblast_arch_kubernetes LANGUAGES CXX)

add_library(codeblast_arch_kubernetes MODULE KubernetesPlugin.cpp)
target_compile_features(codeblast_arch_kubernetes PRIVATE cxx_std_20)
target_include_directories(codeblast_arch_kubernetes PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast_arch_kubernetes PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(codeblast_arch_kubernetes PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)

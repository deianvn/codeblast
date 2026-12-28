cmake_minimum_required(VERSION 3.24)
project(codeblast_lang_java LANGUAGES CXX)

add_library(codeblast_lang_java MODULE JavaPlugin.cpp)
target_compile_features(codeblast_lang_java PRIVATE cxx_std_20)
target_include_directories(codeblast_lang_java PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../common"
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast_lang_java PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(codeblast_lang_java PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)

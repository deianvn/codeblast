cmake_minimum_required(VERSION 3.24)
project(codeblast_lang_python LANGUAGES CXX)

add_library(codeblast_lang_python MODULE PythonPlugin.cpp)
target_compile_features(codeblast_lang_python PRIVATE cxx_std_20)
target_include_directories(codeblast_lang_python PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../common"
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast_lang_python PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(codeblast_lang_python PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)

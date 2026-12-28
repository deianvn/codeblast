add_library(codeblast_ai_codex MODULE CodexPlugin.cpp)
target_include_directories(codeblast_ai_codex PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
)
set_target_properties(codeblast_ai_codex PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast_ai_codex PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(codeblast_ai_codex PRIVATE /W4)
endif()

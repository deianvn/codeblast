add_library(codeblast_ai_antigravity MODULE AntigravityPlugin.cpp)
target_include_directories(codeblast_ai_antigravity PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
)
set_target_properties(codeblast_ai_antigravity PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast_ai_antigravity PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(codeblast_ai_antigravity PRIVATE /W4)
endif()

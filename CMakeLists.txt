cmake_minimum_required(VERSION 3.24)
project(codeblast VERSION 0.1.0 LANGUAGES CXX)
if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CODEBLAST_BUILD_TESTS "Build codeblast unit and headless IDE tests" ${PROJECT_IS_TOP_LEVEL})
option(CODEBLAST_BUILD_MOBILE "Build codeblast-mobile phone companion app" ON)

# Resolve sibling KitState, Kit2D, and KitUI
if(NOT TARGET KitState::core)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitstate/CMakeLists.txt")
        set(KITSTATE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(KITSTATE_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../kitstate" "${CMAKE_CURRENT_BINARY_DIR}/kitstate-build" EXCLUDE_FROM_ALL)
    else()
        find_package(KitState 0.1 CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET Kit2D::scene)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kit2d/CMakeLists.txt")
        include("${CMAKE_CURRENT_SOURCE_DIR}/../kit2d/cmake-modules/Kit2DApplication.cmake")
        kit2d_add_application_runtime()
    else()
        find_package(Kit2D 0.9 CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET KitUI::core)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitui/CMakeLists.txt")
        set(KITUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(KITUI_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
        set(KITUI_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../kitui" "${CMAKE_CURRENT_BINARY_DIR}/kitui-build" EXCLUDE_FROM_ALL)
    else()
        find_package(KitUI 0.1 CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET KitRemote::core)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitremote/CMakeLists.txt")
        set(KITREMOTE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(KITREMOTE_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../kitremote" "${CMAKE_CURRENT_BINARY_DIR}/kitremote-build" EXCLUDE_FROM_ALL)
    else()
        find_package(KitRemote 0.1 CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET KitFS::ui)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitfs/CMakeLists.txt")
        set(KITFS_BUILD_UI ON CACHE BOOL "" FORCE)
        set(KITFS_BUILD_DEMO OFF CACHE BOOL "" FORCE)
        set(KITFS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(KITFS_INSTALL OFF CACHE BOOL "" FORCE)
        set(KITFS_ENABLE_CURL OFF CACHE BOOL "" FORCE)
        set(KITFS_ENABLE_LIBSMB2 OFF CACHE BOOL "" FORCE)
        set(KITFS_KIT2D_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../kit2d" CACHE PATH "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../kitfs" "${CMAKE_CURRENT_BINARY_DIR}/kitfs-build" EXCLUDE_FROM_ALL)
    else()
        find_package(KitFS 0.2 CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET KitTerm::ui)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitterm/CMakeLists.txt")
        set(KITTERM_BUILD_UI ON CACHE BOOL "" FORCE)
        set(KITTERM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(KITTERM_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../kitterm" "${CMAKE_CURRENT_BINARY_DIR}/kitterm-build" EXCLUDE_FROM_ALL)
    else()
        find_package(KitTerm 0.1 CONFIG REQUIRED)
    endif()
endif()

add_library(codeblast_core STATIC
    src/AiAgentView.cpp
    src/ArchitectureModel.cpp
    src/ArchitectureView.cpp
    src/CMakeModel.cpp
    src/CompletionEngine.cpp
    src/FixPromptBuilder.cpp
    src/GitViews.cpp
    src/LanguageAnalyzer.cpp
    src/LiveChangesView.cpp
    src/PluginManager.cpp
    src/ProjectModel.cpp
    src/RemoteHostBridge.cpp
    src/ThemeEditorView.cpp
    src/IdeApp.cpp
)
if(APPLE)
    target_sources(codeblast_core PRIVATE src/NativeMenuBarMac.mm)
    target_link_libraries(codeblast_core PRIVATE "-framework Cocoa")
else()
    target_sources(codeblast_core PRIVATE src/NativeMenuBarStub.cpp)
endif()
target_include_directories(codeblast_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(codeblast_core PRIVATE
    CODEBLAST_DEFAULT_PLUGINS_DIR="${CMAKE_BINARY_DIR}/plugins"
)
target_link_libraries(codeblast_core PUBLIC KitUI::core KitTerm::ui KitState::core KitRemote::core KitFS::ui Kit2D::scene)
if(UNIX AND NOT APPLE)
    target_link_libraries(codeblast_core PRIVATE dl)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast_core PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(codeblast_core PRIVATE /W4)
endif()

# Dynamic shared-library plugins (.dylib / .so / .dll) built into ${CMAKE_BINARY_DIR}/plugins
add_subdirectory(plugins/lang_cpp)
add_subdirectory(plugins/lang_java)
add_subdirectory(plugins/lang_kotlin)
add_subdirectory(plugins/lang_python)
add_subdirectory(plugins/arch_kubernetes)
add_subdirectory(plugins/diag_quality)
add_subdirectory(plugins/ai_antigravity)
add_subdirectory(plugins/ai_codex)
add_subdirectory(plugins/ai_copilot)
add_subdirectory(plugins/ai_claude)

set(CODEBLAST_APP_SOURCES src/Main.cpp)
if(WIN32)
    list(APPEND CODEBLAST_APP_SOURCES assets/icons/codeblast.rc)
elseif(APPLE)
    set(CODEBLAST_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/codeblast.icns")
    set_source_files_properties("${CODEBLAST_MACOS_ICON}" PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources"
    )
    list(APPEND CODEBLAST_APP_SOURCES "${CODEBLAST_MACOS_ICON}")
endif()

add_executable(codeblast ${CODEBLAST_APP_SOURCES})
target_link_libraries(codeblast PRIVATE codeblast_core)
target_compile_definitions(codeblast PRIVATE
    CODEBLAST_DEFAULT_ASSETS_DIR="${CMAKE_BINARY_DIR}/assets"
)
add_dependencies(codeblast codeblast_lang_cpp codeblast_lang_java codeblast_lang_kotlin codeblast_lang_python codeblast_arch_kubernetes codeblast_diag_quality codeblast_ai_antigravity codeblast_ai_codex codeblast_ai_copilot codeblast_ai_claude)
if(APPLE)
    set_target_properties(codeblast PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "CodeBlast"
        MACOSX_BUNDLE_ICON_FILE "codeblast.icns"
    )
endif()
add_custom_command(TARGET codeblast POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/assets/icons"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons"
        "${CMAKE_BINARY_DIR}/assets/icons"
    COMMENT "Copying CodeBlast icon assets into build directory"
)
if(UNIX AND NOT APPLE)
    install(FILES assets/icons/codeblast_256.png DESTINATION share/icons/hicolor/256x256/apps RENAME codeblast.png)
    install(FILES assets/icons/codeblast_512.png DESTINATION share/icons/hicolor/512x512/apps RENAME codeblast.png)
    install(FILES assets/icons/codeblast_icon.png DESTINATION share/icons/hicolor/1024x1024/apps RENAME codeblast.png)
    install(FILES assets/linux/codeblast.desktop DESTINATION share/applications)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(codeblast PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CODEBLAST_BUILD_TESTS)
    enable_testing()
    add_executable(codeblast_tests tests/CodeBlastTests.cpp)
    target_link_libraries(codeblast_tests PRIVATE codeblast_core)
    add_dependencies(codeblast_tests codeblast_lang_cpp codeblast_lang_java codeblast_lang_kotlin codeblast_lang_python codeblast_arch_kubernetes codeblast_diag_quality codeblast_ai_antigravity codeblast_ai_codex codeblast_ai_copilot codeblast_ai_claude)
    target_compile_definitions(codeblast_tests PRIVATE
        CODEBLAST_TEST_PLUGINS_DIR="${CMAKE_BINARY_DIR}/plugins"
    )
    if(TARGET Kit2D::test-support)
        target_link_libraries(codeblast_tests PRIVATE Kit2D::test-support)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(codeblast_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME codeblast_tests COMMAND codeblast_tests)
    set_tests_properties(codeblast_tests PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy"
    )
endif()

if(CODEBLAST_BUILD_MOBILE)
    set(CODEBLAST_MOBILE_BUILD_TESTS ${CODEBLAST_BUILD_TESTS} CACHE BOOL "" FORCE)
    add_subdirectory(mobile)
endif()

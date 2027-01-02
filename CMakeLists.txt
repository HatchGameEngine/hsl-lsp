cmake_minimum_required(VERSION 3.15)

project(hsl-lsp VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Release")
endif()

# Build in the Visual C++ runtime so nobody has to install it
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

find_package(Threads REQUIRED)

# The HSL compiler
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hsl/CMakeLists.txt)
  message(FATAL_ERROR "third_party/hsl is empty. Run: git submodule update --init")
endif()
option(BUILD_NOTEPAD_PLUGIN "Build the Notepad++ plugin" ${WIN32})
set(BUILD_HSL_PROGRAM OFF CACHE BOOL "" FORCE)
set(BUILD_HSLC_PROGRAM OFF CACHE BOOL "" FORCE)
set(BUILD_LIBHSL OFF CACHE BOOL "" FORCE)
set(BUILD_LIBHSLC ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/hsl)

# The engine's API is built into the program
set(HSL_API_DATA ${CMAKE_CURRENT_SOURCE_DIR}/data/HatchAPI.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HSL_API_DATA})
file(READ ${HSL_API_DATA} HSL_API_BYTES HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," HSL_API_BYTES "${HSL_API_BYTES}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/HatchAPI.cpp.new
  "#include <cstddef>\nextern const unsigned char HSL_API[] = {${HSL_API_BYTES}};\nextern const size_t HSL_API_SIZE = sizeof HSL_API;\n")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/HatchAPI.cpp.new ${CMAKE_CURRENT_BINARY_DIR}/HatchAPI.cpp COPYONLY)

add_executable(hsl-lsp
  source/LanguageServer/EngineAPI.cpp
  source/LanguageServer/EntryPoint.cpp
  source/LanguageServer/Files.cpp
  source/LanguageServer/JSON.cpp
  source/LanguageServer/Lexer.cpp
  source/LanguageServer/ScriptChecker.cpp
  source/LanguageServer/Server.cpp
  source/LanguageServer/Service.cpp
  source/LanguageServer/Symbols.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/HatchAPI.cpp
)
target_include_directories(hsl-lsp PRIVATE source)
target_link_libraries(hsl-lsp PRIVATE libhslc Threads::Threads)
if(MSVC)
  target_compile_options(hsl-lsp PRIVATE /utf-8)
  # The compiler is recursive, and half-written scripts can nest deeply
  target_link_options(hsl-lsp PRIVATE /STACK:67108864)
endif()

# The VS Code extension
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/editors/vscode)
  # It runs the server from its bin folder. See editors/README.md.
  add_custom_command(TARGET hsl-lsp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:hsl-lsp> ${CMAKE_CURRENT_SOURCE_DIR}/editors/vscode/bin/$<TARGET_FILE_NAME:hsl-lsp>
  )

  # Makes the .vsix file. It isn't part of a normal build since it needs Node.js.
  if(WIN32)
    set(NPM npm.cmd)
    set(VSCE_TARGET win32-x64)
  else()
    set(NPM npm)
    if(APPLE)
      set(VSCE_TARGET darwin)
    else()
      set(VSCE_TARGET linux)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
      set(VSCE_TARGET ${VSCE_TARGET}-arm64)
    else()
      set(VSCE_TARGET ${VSCE_TARGET}-x64)
    endif()
  endif()
  add_custom_target(vscode-extension
    COMMAND ${NPM} install
    COMMAND ${NPM} run package -- --target ${VSCE_TARGET} # The server in it only runs there
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/editors/vscode
    VERBATIM
  )
  add_dependencies(vscode-extension hsl-lsp)
endif()

# The Notepad++ plugin
if(BUILD_NOTEPAD_PLUGIN)
  set(NPP_SOURCE "editors/notepad++/source")
  add_library(hsl-npp MODULE
    ${NPP_SOURCE}/Client.cpp
    ${NPP_SOURCE}/Editing.cpp
    ${NPP_SOURCE}/Highlight.cpp
    ${NPP_SOURCE}/Plugin.cpp
    ${NPP_SOURCE}/Plugin.rc
    ${NPP_SOURCE}/Project.cpp
    source/LanguageServer/JSON.cpp
    source/LanguageServer/Lexer.cpp
  )
  target_include_directories(hsl-npp PRIVATE source)
  target_compile_definitions(hsl-npp PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(hsl-npp PRIVATE comctl32 gdi32 ole32 user32 uxtheme)
  if(MSVC)
    target_compile_options(hsl-npp PRIVATE /utf-8 /W4)
    # Keeps the path to your folders out of the DLL
    target_link_options(hsl-npp PRIVATE /PDBALTPATH:%_PDB%)
  endif()

  # Notepad++ needs the plugin's folder to have the same name as the DLL. The server goes next to it.
  set_target_properties(hsl-npp PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>/hsl-npp)
  add_custom_command(TARGET hsl-npp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:hsl-lsp> $<TARGET_FILE_DIR:hsl-npp>
  )
  add_dependencies(hsl-npp hsl-lsp)
endif()

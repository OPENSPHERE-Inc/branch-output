cmake_minimum_required(VERSION 3.16...3.26)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(ENABLE_LOCK_CHECKS "Log lock ownership and UI thread rule violations" OFF)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME} PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header
                                  -Wno-comma>)
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON
               AUTOUIC ON
               AUTORCC ON)
endif()

if(ENABLE_LOCK_CHECKS)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE ENABLE_LOCK_CHECKS)
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE src/plugin-main.cpp
          src/branch-output.cpp
          src/plugin-hotkey.cpp
          src/plugin-streaming.cpp
          src/plugin-stream-recording.cpp
          src/plugin-replay-buffer.cpp
          src/plugin-ui.cpp
          src/plugin-program.cpp
          src/program-manager.cpp
          src/utils.cpp
          src/locking.cpp
          src/audio/audio-capture.cpp
          src/video/filter-video-capture.cpp
          src/video/crop-rect-preview-renderer.cpp
          src/video/main-texture-proxy.cpp
          src/UI/output-status-dock.cpp
          src/UI/resources.qrc)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

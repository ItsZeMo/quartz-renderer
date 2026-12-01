cmake_minimum_required(VERSION 3.25)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

if (NOT GEODE_TARGET_PLATFORM STREQUAL "iOS")
    message(FATAL_ERROR "Quartz Renderer only supports iOS. Build with: geode build -p ios")
endif()

set(CMAKE_SYSTEM_NAME "iOS")
set(CMAKE_OSX_ARCHITECTURES "arm64")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0")

project(QuartzRenderer VERSION 0.2.0 LANGUAGES C CXX OBJC OBJCXX)
set(CMAKE_OBJCXX_STANDARD 23)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

set(QUARTZ_CXX_SOURCES
    src/main.cpp
    src/render/naming.cpp
    src/render/pass.cpp
    src/render/dsp.cpp
    src/render/renderer.cpp
    src/hooks/CCDirector.cpp
    src/hooks/CCScheduler.cpp
    src/hooks/FMODAudioEngine.cpp
    src/hooks/PlayLayer.cpp
    src/hooks/PauseLayer.cpp
    src/hooks/LevelInfoLayer.cpp
    src/hooks/GJBaseGameLayer.cpp
    src/hooks/CCEGLView.cpp
    src/ui/RenderPopup.cpp
)

set(QUARTZ_OBJCXX_SOURCES
    src/render/texture.mm
    src/render/encoder.mm
    src/platform/ios.mm
)
set_source_files_properties(${QUARTZ_OBJCXX_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-fobjc-arc;-fobjc-arc-exceptions"
)

add_library(${PROJECT_NAME} SHARED ${QUARTZ_CXX_SOURCES} ${QUARTZ_OBJCXX_SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE src)
target_compile_definitions(${PROJECT_NAME} PRIVATE GLES_SILENCE_DEPRECATION)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

target_link_libraries(${PROJECT_NAME}
    "-framework AVFoundation"
    "-framework CoreMedia"
    "-framework CoreVideo"
    "-framework VideoToolbox"
    "-framework AudioToolbox"
    "-framework OpenGLES"
    "-framework UIKit"
    "-framework Foundation"
)

setup_geode_mod(${PROJECT_NAME})

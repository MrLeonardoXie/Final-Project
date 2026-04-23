cmake_minimum_required(VERSION 3.20)

project(multimedia_segmenter LANGUAGES CXX OBJCXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_library(FOUNDATION_FRAMEWORK Foundation REQUIRED)
find_library(AVFOUNDATION_FRAMEWORK AVFoundation REQUIRED)
find_library(COREMEDIA_FRAMEWORK CoreMedia REQUIRED)
find_library(COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)

add_executable(multimedia_segmenter
    src/main.cpp
    src/pipeline/project_pipeline.cpp
    src/common/utils.cpp
    src/common/json_bridge.mm
    src/media/media_analyzer.mm
)

target_include_directories(multimedia_segmenter PRIVATE src)

target_compile_options(multimedia_segmenter PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>
)

target_link_libraries(multimedia_segmenter PRIVATE
    ${FOUNDATION_FRAMEWORK}
    ${AVFOUNDATION_FRAMEWORK}
    ${COREMEDIA_FRAMEWORK}
    ${COREGRAPHICS_FRAMEWORK}
)

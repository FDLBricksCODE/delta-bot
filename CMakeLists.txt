cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")

project(DeltaBot VERSION 1.0.0)

add_library(${PROJECT_NAME} SHARED src/Bot.cpp src/Hooks.cpp src/UI.cpp)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Set the GEODE_SDK environment variable")
endif()
add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

CPMAddPackage(
    NAME libGDR
    GITHUB_REPOSITORY maxnut/GDReplayFormat
    GIT_TAG a55d2bf7db6302499d5c26e7e228eefd6a8636dd
    DOWNLOAD_ONLY YES
)
target_include_directories(${PROJECT_NAME} PRIVATE ${libGDR_SOURCE_DIR}/include)

setup_geode_mod(${PROJECT_NAME})

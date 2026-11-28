cmake_minimum_required(VERSION 3.16)
project(microui_demo LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Put built executables and shared libraries in the same output folder
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")

add_subdirectory(vendored/SDL EXCLUDE_FROM_ALL)

add_executable(${PROJECT_NAME} WIN32
    src/main.c
    src/renderer.c
    vendored/microui/microui.c
)

target_include_directories(${PROJECT_NAME} PRIVATE
    src
    shaders
    vendored/microui
)


target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -pedantic)

target_link_libraries(${PROJECT_NAME} PRIVATE SDL3::SDL3)


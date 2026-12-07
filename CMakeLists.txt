cmake_minimum_required(VERSION 3.20)
project(BatmanAcArPatcher LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(${PROJECT_NAME} WIN32
    src/main.cpp
 "src/lzo1x.h" "src/lzo1x.cpp" "src/sgd_processing.h" "src/sgd_processing.cpp" "src/flag_inspector.h" "src/flag_inspector.cpp" "src/patcher.h" "src/patcher.cpp" "src/resource.h" "src/resources.rc")

target_compile_definitions(${PROJECT_NAME} PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    gdiplus
)

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W4 /utf-8)
    set_property(TARGET ${PROJECT_NAME} PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()
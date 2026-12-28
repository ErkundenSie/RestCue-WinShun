cmake_minimum_required(VERSION 3.16)
project(RestCueWinShun VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build configuration" FORCE)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")

include(CTest)

if(BUILD_TESTING)
    add_executable(timer_tests tests/timer_tests.cpp src/timer.hpp)
    target_include_directories(timer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(timer_tests PRIVATE cxx_std_17)
    add_test(NAME timer_tests COMMAND timer_tests)
endif()

if(WIN32)
    enable_language(RC)

    add_executable(RestCuePlugin
        src/main.cpp
        src/winshun.h
        src/idle_trim.hpp
        src/timer.hpp
        src/settings.hpp
        src/theme.hpp
        src/ui_engine.hpp
        src/resource.h
        src/restcue_plugin.rc
    )
    target_include_directories(RestCuePlugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(RestCuePlugin PRIVATE cxx_std_17)
    target_compile_definitions(RestCuePlugin PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
    target_link_libraries(RestCuePlugin PRIVATE user32 gdi32 gdiplus d2d1 dwrite comctl32 dwmapi psapi)
    if(MSVC)
        target_compile_options(RestCuePlugin PRIVATE /W4 /utf-8 /permissive-)
        target_link_options(RestCuePlugin PRIVATE "/MANIFEST:NO")
        set_property(TARGET RestCuePlugin PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
        target_compile_options(RestCuePlugin PRIVATE -Wall -Wextra -Wpedantic)
        target_link_options(RestCuePlugin PRIVATE -static)
    endif()

    if(BUILD_TESTING)
        add_executable(overlay_tests tests/overlay_tests.cpp src/theme.hpp)
        target_include_directories(overlay_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_features(overlay_tests PRIVATE cxx_std_17)
        target_compile_definitions(overlay_tests PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
        target_link_libraries(overlay_tests PRIVATE gdiplus d2d1 dwrite gdi32 user32)
        if(MSVC)
            target_compile_options(overlay_tests PRIVATE /W4 /utf-8 /permissive-)
            set_property(TARGET overlay_tests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endif()
        add_test(NAME overlay_tests COMMAND overlay_tests)

        add_executable(protocol_tests tests/protocol_tests.cpp src/winshun.h)
        target_include_directories(protocol_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_features(protocol_tests PRIVATE cxx_std_17)
        target_compile_definitions(protocol_tests PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
        if(MSVC)
            target_compile_options(protocol_tests PRIVATE /W4 /utf-8 /permissive-)
            set_property(TARGET protocol_tests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endif()
        add_test(NAME protocol_tests COMMAND protocol_tests $<TARGET_FILE:RestCuePlugin>)
    endif()
endif()

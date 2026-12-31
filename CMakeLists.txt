cmake_minimum_required(VERSION 3.20)
project(Frames VERSION 1.5.0 LANGUAGES CXX RC)

add_executable(Frames WIN32
    src/main.cpp
    src/media.cpp
    src/media.h
    src/frames.rc
)

target_compile_features(Frames PRIVATE cxx_std_17)
set_target_properties(Frames PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

target_compile_definitions(Frames PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(Frames PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8 /permissive->)
target_link_libraries(Frames PRIVATE gdiplus mfplat mfreadwrite mfuuid ole32 comdlg32 shell32 shlwapi user32 gdi32)

cmake_minimum_required(VERSION 3.25)

project(UnityScript
    VERSION 0.1.0
    LANGUAGES CXX
)

# ----------------------------------------------------------------------
# Library
# ----------------------------------------------------------------------

add_library(UnityScript INTERFACE)
add_library(UnityScript::UnityScript ALIAS UnityScript)

target_compile_features(UnityScript INTERFACE cxx_std_23)

target_include_directories(UnityScript INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_compile_options(UnityScript INTERFACE
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8 /EHs- /EHc- /D_HAS_EXCEPTIONS=0 /GR->
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -fno-exceptions -fno-unwind-tables -fno-rtti>
)

if(UnityScript_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

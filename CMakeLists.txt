cmake_minimum_required(VERSION 3.24)
project(HoshimiEXT LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Hoshimi-EXT requires Windows x64.")
endif()

add_library(HoshimiExt SHARED native/dllmain.cpp native/runtime.cpp)
target_include_directories(HoshimiExt PUBLIC include)
target_compile_definitions(HoshimiExt PRIVATE HOSHIMI_EXT_BUILD)

add_executable(HoshimiExtHost tools/host.cpp)
target_link_libraries(HoshimiExtHost PRIVATE HoshimiExt advapi32 bcrypt)

foreach(target HoshimiExt HoshimiExtHost)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
        target_link_options(${target} PRIVATE /DYNAMICBASE /NXCOMPAT)
    endif()
endforeach()

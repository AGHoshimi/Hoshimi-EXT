cmake_minimum_required(VERSION 3.24)
project(HoshimiEXT LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Hoshimi-EXT requires Windows x64.")
endif()

include(FetchContent)
FetchContent_Declare(minhook
    URL https://codeload.github.com/TsudaKageyu/minhook/tar.gz/c3fcafdc10146beb5919319d0683e44e3c30d537
    URL_HASH SHA256=31757833475be039c16359d4e276e718db6ba2ba61a6b870053a112106015822
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR src)
FetchContent_MakeAvailable(minhook)
add_library(minhook STATIC
    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${minhook_SOURCE_DIR}/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)
set_target_properties(minhook PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(HoshimiExt SHARED native/dllmain.cpp native/runtime.cpp native/lua_hook.cpp native/native_logs.cpp)
target_include_directories(HoshimiExt PUBLIC include)
target_compile_definitions(HoshimiExt PRIVATE HOSHIMI_EXT_BUILD)
target_link_libraries(HoshimiExt PRIVATE minhook bcrypt)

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

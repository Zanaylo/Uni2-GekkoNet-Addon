cmake_minimum_required(VERSION 3.24)
project(UNI2-GekkoNet LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/MP /W3)
    add_compile_definitions(
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
endif()

include(FetchContent)

# --- FreeType (static, minimal, for RmlUi font rendering) ---
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG VER-2-13-3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(freetype)

if(NOT TARGET Freetype::Freetype)
    add_library(Freetype::Freetype ALIAS freetype)
endif()
set(FREETYPE_INCLUDE_DIRS "${freetype_SOURCE_DIR}/include" CACHE PATH "" FORCE)
set(FREETYPE_LIBRARIES freetype CACHE STRING "" FORCE)
set(FREETYPE_FOUND TRUE CACHE BOOL "" FORCE)

# --- RmlUi (static, core only, custom D3D9 renderer) ---
set(RMLUI_BACKEND "auto" CACHE STRING "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
set(RMLUI_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(RMLUI_SVG_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_LOTTIE_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
set(RMLUI_STATIC_LIB ON CACHE BOOL "" FORCE)

FetchContent_Declare(
    RmlUi
    GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
    GIT_TAG 6.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(RmlUi)

# --- GekkoLib (static) ---
file(GLOB GEKKOLIB_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/depends/GekkoLib/src/*.cpp"
)

add_library(GekkoLib STATIC ${GEKKOLIB_SOURCES})
target_include_directories(GekkoLib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/depends/GekkoLib/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/depends/GekkoLib/include/private"
    "${CMAKE_CURRENT_SOURCE_DIR}/depends/GekkoLib/thirdparty"
)
target_compile_definitions(GekkoLib PRIVATE GEKKONET_STATIC)

# --- GekkoNet Addon DLL ---
add_library(GekkoNet SHARED
    src/AddonMain.cpp
    src/GekkoAddonConfig.h
    src/GekkoSessionBackend.cpp
    src/GekkoSessionBackend.h
    src/NegotiationProtocol.cpp
    src/NegotiationProtocol.h
    src/SteamTransport.cpp
    src/SteamTransport.h
    src/Ui/RmlSystemInterface.cpp
    src/Ui/RmlSystemInterface.h
    src/Ui/RmlD3D9Renderer.cpp
    src/Ui/RmlD3D9Renderer.h
    src/Ui/GekkoRmlUi.cpp
    src/Ui/GekkoRmlUi.h
    GekkoNet.def
    GekkoNet.rc
)

target_include_directories(GekkoNet PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(GekkoNet PRIVATE
    GEKKONET_STATIC
    RMLUI_STATIC_LIB
)

target_link_libraries(GekkoNet PRIVATE
    GekkoLib
    RmlUi::Core
    d3d9
    ws2_32
    winmm
)

set_target_properties(GekkoNet PROPERTIES
    OUTPUT_NAME "GekkoNet"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin/$<CONFIG>"
)

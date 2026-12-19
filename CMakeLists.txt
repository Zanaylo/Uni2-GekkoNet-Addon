cmake_minimum_required(VERSION 3.24)
project(UNI2-GekkoNet LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GEKKONET_ENABLE_LOOPBACK "Include local 1-PC loopback test harness in GekkoNet.dll" OFF)

if(MSVC)
    add_compile_options(/MP /W3 /GS /guard:cf)
    add_compile_definitions(
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
endif()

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
target_compile_definitions(GekkoLib PRIVATE GEKKONET_STATIC GEKKONET_NO_ASIO)

set(GEKKONET_DOMAIN_SOURCES
    src/Core/InputHistory.cpp
    src/Domain/AdaptiveTuning.cpp
    src/Domain/AutoTuning.cpp
    src/Domain/ClockFilter.cpp
    src/Domain/LinkProbe.cpp
    src/Domain/MicroProfiler.cpp
    src/Domain/NegotiationProtocol.cpp
    src/Domain/PacingPolicy.cpp
    src/Domain/PacketDeduplicator.cpp
    src/Domain/PhaseAligner.cpp
    src/Domain/ReadoutText.cpp
    src/Domain/RollbackWindow.cpp
    src/Domain/SoundRewind.cpp
    src/Domain/SpectatorStream.cpp
    src/Domain/SpectatorSyncPolicy.cpp
    src/Domain/StreamingQuantile.cpp
    src/Domain/VanillaSpectatorRelay.cpp
)

set(GEKKONET_DLL_SOURCES
    ${GEKKONET_DOMAIN_SOURCES}
    src/AddonMain.cpp
    src/Core/AddonHost.cpp
    src/Core/ConfigReader.cpp
    src/Infra/Clock.cpp
    src/Infra/DualPathTransport.cpp
    src/Infra/GameBinding.cpp
    src/Infra/GameMemory.cpp
    src/Infra/GameProfile.cpp
    src/Infra/GgpoPlayers.cpp
    src/Infra/SteamMessagesTransport.cpp
    src/Infra/SteamTransport.cpp
    src/Session/GekkoHelpers.cpp
    src/Session/HybridSession.cpp
    src/Session/HybridSpectatorSession.cpp
    src/Session/SessionBackend.cpp
    src/Session/VsScreenSync.cpp
    src/Ui/BattleReadout.cpp
    src/Ui/DelayHud.cpp
    src/Ui/PresenceBadge.cpp
    GekkoNet.def
    GekkoNet.rc
)

if(GEKKONET_ENABLE_LOOPBACK)
    list(APPEND GEKKONET_DLL_SOURCES
        src/Infra/LoopbackTransport.cpp
        src/Session/LoopbackLauncher.cpp
        src/Session/LoopbackPeer.cpp
    )
endif()

# --- GekkoNet Addon DLL ---
add_library(GekkoNet SHARED ${GEKKONET_DLL_SOURCES})

target_include_directories(GekkoNet PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(GekkoNet PRIVATE GEKKONET_STATIC GEKKONET_NO_ASIO)
if(GEKKONET_ENABLE_LOOPBACK)
    target_compile_definitions(GekkoNet PRIVATE GEKKONET_ENABLE_LOOPBACK)
endif()

target_link_libraries(GekkoNet PRIVATE GekkoLib)
if(GEKKONET_ENABLE_LOOPBACK)
    target_link_libraries(GekkoNet PRIVATE ws2_32)
endif()

if(MSVC)
    target_link_options(GekkoNet PRIVATE /GUARD:CF /DYNAMICBASE /NXCOMPAT /SAFESEH)
endif()

set_target_properties(GekkoNet PROPERTIES
    OUTPUT_NAME "GekkoNet"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin/$<CONFIG>"
)

# --- Unit Tests (pure Core/Domain modules) ---
add_executable(GekkoNetTests
    tests/UnitTests.cpp
    src/Infra/GameProfile.cpp
    src/Infra/GgpoPlayers.cpp
    ${GEKKONET_DOMAIN_SOURCES}
)

target_include_directories(GekkoNetTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

set_target_properties(GekkoNetTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin/$<CONFIG>"
)

# --- Two-Peer Discrete-Event Network Simulator ---
add_executable(GekkoNetSimTests
    tests/SimBenchmark.cpp
    src/Infra/Clock.cpp
    src/Infra/LoopbackTransport.cpp
    src/Session/GekkoHelpers.cpp
    src/Session/LoopbackPeer.cpp
    ${GEKKONET_DOMAIN_SOURCES}
)

target_include_directories(GekkoNetSimTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(GekkoNetSimTests PRIVATE GEKKONET_STATIC)

target_link_libraries(GekkoNetSimTests PRIVATE
    GekkoLib
    ws2_32
)

set_target_properties(GekkoNetSimTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin/$<CONFIG>"
)

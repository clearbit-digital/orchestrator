cmake_minimum_required(VERSION 3.21)
project(Orchestrator VERSION 0.1.0 LANGUAGES CXX)

# Single-config generators (Ninja, Makefiles): optimised unless asked otherwise.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

option(ORCH_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(ORCH_PREVIEWS "Ship the QML preview harnesses (--view cards, gallery/Gallery_Pages.qml) in the app" ON)
option(ORCH_BUILD_TESTS "Build the unit tests (ctest) and the orch-itest integration driver" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Network Svg DBus Concurrent)
find_package(PkgConfig REQUIRED)
pkg_check_modules(VTERM REQUIRED IMPORTED_TARGET vterm)

qt_standard_project_setup(REQUIRES 6.8)

# Warnings and sanitizers for every target of ours (link `orch_build_flags`).
add_library(orch_build_flags INTERFACE)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(orch_build_flags INTERFACE -Wall -Wextra -Wno-missing-field-initializers)
    if(ORCH_SANITIZE)
        target_compile_options(orch_build_flags INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(orch_build_flags INTERFACE -fsanitize=address,undefined)
    endif()
endif()

# ---------------------------------------------------------------------------
# Core (integration layer) — owned by the integration work stream.
# ---------------------------------------------------------------------------
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/core/*.cpp
    ${CMAKE_SOURCE_DIR}/src/core/*.h)

# ---------------------------------------------------------------------------
# UI helpers (C++ used only by the QML front end) — owned by the UI work stream.
# ---------------------------------------------------------------------------
file(GLOB UI_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/ui/*.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/*.h)

file(GLOB_RECURSE QML_SOURCES CONFIGURE_DEPENDS
    RELATIVE ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/qml/*.qml)
if(NOT ORCH_PREVIEWS)
    list(FILTER QML_SOURCES EXCLUDE REGEX "(Preview|/Gallery_[^/]*)\\.qml$")
endif()

file(GLOB_RECURSE ASSET_FILES CONFIGURE_DEPENDS
    RELATIVE ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/assets/*)

file(GLOB INTEGRATION_FILES CONFIGURE_DEPENDS
    RELATIVE ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/resources/integration/*)

# QML singletons: any qml file named Theme.qml / Icons.qml etc. listed here.
foreach(qmlfile ${QML_SOURCES})
    get_filename_component(qmlname ${qmlfile} NAME_WE)
    if(qmlname MATCHES "^(Theme|Icons|Fmt|Store|Ambient)$")
        set_source_files_properties(${qmlfile} PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
    endif()
endforeach()

# ---------------------------------------------------------------------------
# orch-bridge: tiny helper the agents launch (stdio MCP server / hook relay).
# ---------------------------------------------------------------------------
add_executable(orch-bridge src/bridge/bridge_main.cpp)
# plain POSIX, no Qt
set_target_properties(orch-bridge PROPERTIES WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
target_link_libraries(orch-bridge PRIVATE orch_build_flags)
# basebox boxes run it from their service directory (src/core/Boxes.h): static, it runs in a box of any distro.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_LINK_OPTIONS -static)
check_cxx_source_compiles("#include <string>\nint main(int c, char **v) { return int(std::string(v[0]).size()) + c; }" ORCH_STATIC_LINK_WORKS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(ORCH_STATIC_LINK_WORKS)
    target_link_options(orch-bridge PRIVATE -static)
else()
    message(WARNING "orch-bridge can't be linked statically (install the static C/C++ libraries, e.g. glibc-static and "
                    "libstdc++-static): basebox boxes whose root has an older C library won't be able to run it")
endif()

# agentkit is a separate library. A sibling checkout (../agentkit) is used when present; otherwise the
# bundled copy in third_party/agentkit keeps a standalone clone buildable.
if(EXISTS ${CMAKE_SOURCE_DIR}/../agentkit/CMakeLists.txt)
    add_subdirectory(${CMAKE_SOURCE_DIR}/../agentkit ${CMAKE_BINARY_DIR}/agentkit)
else()
    add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/agentkit ${CMAKE_BINARY_DIR}/agentkit)
endif()

# Core logic as one library: what orchestrator-server runs (and the test drivers link).
qt_add_library(orch_core STATIC ${CORE_SOURCES})
qt_add_resources(orch_core "orch_core_integration" PREFIX "/" BASE ${CMAKE_SOURCE_DIR}
    FILES ${CMAKE_SOURCE_DIR}/resources/integration/orchestrator-mod.mjs ${CMAKE_SOURCE_DIR}/resources/integration/app-guide.md)
target_include_directories(orch_core PUBLIC ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(orch_core PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Network Qt6::DBus Qt6::Concurrent util agentkit orch_build_flags)
add_dependencies(orch_core orch-bridge)
# moc's description of the core classes: input of the UI's proxy generator
qt_extract_metatypes(orch_core)
get_target_property(ORCH_CORE_METATYPES orch_core INTERFACE_QT_META_TYPES_BUILD_FILE)

# ---------------------------------------------------------------------------
# Client/server split. orchestrator-server runs the core and serves its QML-facing objects over a
# local socket (src/server, protocol in src/remote); the UI mirrors them through proxy classes that
# orch-proxygen generates from the core's moc data (same names and API, so the QML is unchanged).
# ---------------------------------------------------------------------------
add_executable(orch-proxygen tools/proxygen/proxygen.cpp)
target_link_libraries(orch-proxygen PRIVATE Qt6::Core orch_build_flags)
set(ORCH_REMOTE_GEN ${CMAKE_BINARY_DIR}/remote_gen)
add_custom_command(
    OUTPUT ${ORCH_REMOTE_GEN}/proxygen.stamp
    BYPRODUCTS ${ORCH_REMOTE_GEN}/RemoteTypes.h ${ORCH_REMOTE_GEN}/RemoteTypes.cpp ${ORCH_REMOTE_GEN}/RemoteProtocol.h
    COMMAND orch-proxygen ${ORCH_CORE_METATYPES} ${CMAKE_SOURCE_DIR}/src/client/remote.json ${ORCH_REMOTE_GEN}
    DEPENDS orch-proxygen ${ORCH_CORE_METATYPES} ${CMAKE_SOURCE_DIR}/src/client/remote.json
    COMMENT "Generating the UI's proxies for the server's classes")
add_custom_target(orch_remote_gen DEPENDS ${ORCH_REMOTE_GEN}/proxygen.stamp)

qt_add_executable(orchestrator-server
    src/server/server_main.cpp
    src/server/ObjectServer.cpp src/server/ObjectServer.h
    src/remote/Wire.cpp src/remote/Wire.h)
set_target_properties(orchestrator-server PROPERTIES WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
target_include_directories(orchestrator-server PRIVATE ${CMAKE_SOURCE_DIR}/src/server ${CMAKE_SOURCE_DIR}/src/remote ${ORCH_REMOTE_GEN})
target_link_libraries(orchestrator-server PRIVATE orch_core orch_build_flags)
add_dependencies(orchestrator-server orch_remote_gen orch-bridge)

# The UI. It has no core code: App, Agent, … are the generated proxies (registered by its QML module).
file(GLOB CLIENT_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/client/*.cpp
    ${CMAKE_SOURCE_DIR}/src/client/*.h)
qt_add_executable(orchestrator
    src/main.cpp
    ${UI_SOURCES}
    ${CLIENT_SOURCES}
    src/remote/Wire.cpp src/remote/Wire.h
    ${ORCH_REMOTE_GEN}/RemoteTypes.cpp ${ORCH_REMOTE_GEN}/RemoteTypes.h
)
set_property(TARGET orchestrator APPEND PROPERTY AUTOGEN_TARGET_DEPENDS orch_remote_gen)

# Resources under the default qrc:/qt/qml/Orchestrator/, so loadFromModule finds the module inside the
# binary even with no Orchestrator/ directory next to it (e.g. when started through a basebox command shim).
# macOS: the filesystem is case-insensitive, so a module directory "Orchestrator/" would collide with the
# "orchestrator" executable. Keep the module under qml/ there.
if(APPLE)
    set(ORCH_QML_OUT OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml/Orchestrator)
endif()
qt_add_qml_module(orchestrator
    URI Orchestrator
    VERSION 1.0
    ${ORCH_QML_OUT}
    QML_FILES ${QML_SOURCES}
)
# Assets stay at qrc:/assets/ (Icons.url, IconProvider, the fonts and window icon in main.cpp).
qt_add_resources(orchestrator "orchestrator_assets" PREFIX "/" BASE ${CMAKE_SOURCE_DIR} FILES ${ASSET_FILES})

target_include_directories(orchestrator PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/client ${CMAKE_SOURCE_DIR}/src/remote ${ORCH_REMOTE_GEN})

target_link_libraries(orchestrator PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Network Qt6::Svg Qt6::Concurrent
    PkgConfig::VTERM util orch_build_flags)
# building the UI builds the server it starts (same version: see Backend)
add_dependencies(orchestrator orch_remote_gen orchestrator-server orch-bridge)

if(ORCH_BUILD_TESTS)
    enable_testing()
    # Integration test driver (integration stream)
    include(${CMAKE_SOURCE_DIR}/tests/itest.cmake OPTIONAL)
    # Unit tests: no network, no model calls (`ctest --test-dir build`)
    include(${CMAKE_SOURCE_DIR}/tests/unit/unit.cmake OPTIONAL)
    # Client/server split: orch-rtest (headless client) and tst_remote (UI mirror vs a demo server)
    include(${CMAKE_SOURCE_DIR}/tests/remote/remote.cmake OPTIONAL)
endif()

# Integration stream: system integration + install rules
include(${CMAKE_SOURCE_DIR}/cmake/extras.cmake OPTIONAL)
# dist/: runnable bundle, refreshed after every build of build/
include(${CMAKE_SOURCE_DIR}/cmake/dist.cmake)

# Client side of the client/server split, without QML: the UI's proxies + RemoteClient.
# (These targets must not link orch_core: the proxies have the core classes' names.)
set(ORCH_REMOTE_CLIENT_SOURCES
    ${CLIENT_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/remote/Wire.cpp ${CMAKE_SOURCE_DIR}/src/remote/Wire.h
    ${ORCH_REMOTE_GEN}/RemoteTypes.cpp ${ORCH_REMOTE_GEN}/RemoteTypes.h)

function(orch_remote_client_target name)
    target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src/client ${CMAKE_SOURCE_DIR}/src/remote ${ORCH_REMOTE_GEN})
    target_link_libraries(${name} PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Network orch_build_flags)
    set_property(TARGET ${name} APPEND PROPERTY AUTOGEN_TARGET_DEPENDS orch_remote_gen)
    add_dependencies(${name} orch_remote_gen orchestrator-server)
endfunction()

# Live-test driver: `orch-rtest status|approve|wait|create|send|setting|quit [--server <socket>]`
qt_add_executable(orch-rtest ${CMAKE_SOURCE_DIR}/tests/remote/rtest.cpp ${ORCH_REMOTE_CLIENT_SOURCES})
set_target_properties(orch-rtest PROPERTIES WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
orch_remote_client_target(orch-rtest)

# Unit test: mirrors a demo server (no model calls) and checks properties, rows, calls, writes, signals, reconnects.
find_package(Qt6 REQUIRED COMPONENTS Test)
qt_add_executable(tst_remote ${CMAKE_SOURCE_DIR}/tests/remote/tst_remote.cpp ${ORCH_REMOTE_CLIENT_SOURCES})
orch_remote_client_target(tst_remote)
target_link_libraries(tst_remote PRIVATE Qt6::Test)
target_compile_definitions(tst_remote PRIVATE ORCH_SERVER_BIN="$<TARGET_FILE:orchestrator-server>")
add_test(NAME tst_remote COMMAND tst_remote)
set_tests_properties(tst_remote PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 180)

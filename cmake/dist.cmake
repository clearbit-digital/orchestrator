# dist/: a runnable bundle of the build (binaries, QML module, launcher files; see resources/dist/README.md),
# refreshed after every build. Only the main build directory (build/) writes it by default, so debug, test and
# per-agent builds in build-*/ never replace what you run from there; -DORCH_DIST=ON|OFF overrides.
if(CMAKE_BINARY_DIR STREQUAL "${CMAKE_SOURCE_DIR}/build")
    set(_orch_dist_default ON)
else()
    set(_orch_dist_default OFF)
endif()
option(ORCH_DIST "Refresh dist/ (a runnable bundle) after every build" ${_orch_dist_default})
set(ORCH_DIST_DIR "${CMAKE_SOURCE_DIR}/dist" CACHE PATH "Where ORCH_DIST puts the runnable bundle")

if(ORCH_DIST)
    add_custom_target(orch_dist ALL
        COMMAND "${CMAKE_COMMAND}" "-DDIST_DIR=${ORCH_DIST_DIR}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
                "-DUI=$<TARGET_FILE:orchestrator>" "-DSERVER=$<TARGET_FILE:orchestrator-server>"
                "-DBRIDGE=$<TARGET_FILE:orch-bridge>"
                "-DQML_DIR=$<TARGET_PROPERTY:orchestrator,QT_QML_MODULE_OUTPUT_DIRECTORY>"
                "-DSTAMP=${ORCH_REMOTE_GEN}/proxygen.stamp"
                -P "${CMAKE_SOURCE_DIR}/cmake/make-dist.cmake"
        VERBATIM)
    add_dependencies(orch_dist orchestrator orchestrator-server orch-bridge)
endif()

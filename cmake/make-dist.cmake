# Refreshes the runnable bundle (dist/) from a build. Run by the orch_dist target (cmake/dist.cmake):
#   cmake -DDIST_DIR=… -DSOURCE_DIR=… -DUI=… -DSERVER=… -DBRIDGE=… -DQML_DIR=… -DSTAMP=… -P make-dist.cmake
# A changed file is written next to its target and renamed over it, so programs running from dist/ keep
# working (no "text file busy") and get the new build when they next start.

set(_updated 0)

# macOS is case-insensitive: Orchestrator/ would collide with the orchestrator executable.
if(APPLE)
    set(QML_DEST "qml/Orchestrator")
else()
    set(QML_DEST "Orchestrator")
endif()

function(dist_put src dst)
    if(EXISTS "${dst}" AND NOT "${src}" IS_NEWER_THAN "${dst}")
        return()
    endif()
    get_filename_component(dir "${dst}" DIRECTORY)
    file(MAKE_DIRECTORY "${dir}")
    file(COPY_FILE "${src}" "${dst}.part")
    file(RENAME "${dst}.part" "${dst}")
    math(EXPR n "${_updated} + 1")
    set(_updated ${n} PARENT_SCOPE)
endfunction()

dist_put("${UI}" "${DIST_DIR}/orchestrator")
dist_put("${SERVER}" "${DIST_DIR}/orchestrator-server")
dist_put("${BRIDGE}" "${DIST_DIR}/orch-bridge")
dist_put("${SOURCE_DIR}/resources/desktop/orchestrator.desktop" "${DIST_DIR}/orchestrator.desktop")
dist_put("${SOURCE_DIR}/assets/app-icon.svg" "${DIST_DIR}/orchestrator.svg")

# The QML module the window loads from its own directory; files gone from the build go from dist/ too.
file(GLOB_RECURSE _qml RELATIVE "${QML_DIR}" "${QML_DIR}/*")
list(FILTER _qml EXCLUDE REGEX "\\.qrc$")
foreach(f IN LISTS _qml)
    dist_put("${QML_DIR}/${f}" "${DIST_DIR}/${QML_DEST}/${f}")
endforeach()
file(GLOB_RECURSE _old RELATIVE "${DIST_DIR}/${QML_DEST}" "${DIST_DIR}/${QML_DEST}/*")
foreach(f IN LISTS _old)
    if(NOT f IN_LIST _qml)
        file(REMOVE "${DIST_DIR}/${QML_DEST}/${f}")
        math(EXPR _updated "${_updated} + 1")
    endif()
endforeach()

# The README names the interface hash a phone build has to match.
file(STRINGS "${STAMP}" ORCH_INTERFACE_HASH LIMIT_COUNT 1)
configure_file("${SOURCE_DIR}/resources/dist/README.md" "${DIST_DIR}/README.md" @ONLY)

if(_updated GREATER 0)
    message(STATUS "dist: ${_updated} file(s) updated in ${DIST_DIR}")
endif()

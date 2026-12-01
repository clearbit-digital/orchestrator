# Integration-stream build extras: system integration + install rules.
include(GNUInstallDirs)
install(TARGETS orchestrator orchestrator-server orch-bridge RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(NOT APPLE) # freedesktop launcher entry and icon: Linux only
install(FILES ${CMAKE_SOURCE_DIR}/resources/desktop/orchestrator.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_SOURCE_DIR}/assets/app-icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME orchestrator.svg)
endif()

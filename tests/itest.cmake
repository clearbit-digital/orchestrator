# Headless integration driver for the core layer (owned by the integration stream).
qt_add_executable(orch-itest ${CMAKE_SOURCE_DIR}/tests/itest.cpp)
target_link_libraries(orch-itest PRIVATE orch_core)

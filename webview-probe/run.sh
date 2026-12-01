#!/bin/bash
# Runs the probe against the locally extracted WebEngine (no root needed).
D=$(cd "$(dirname "$0")" && pwd); R=$D/root/usr
export LD_LIBRARY_PATH=$R/lib QML_IMPORT_PATH=$R/lib/qt6/qml QT_PLUGIN_PATH=$R/lib/qt6/plugins
export QTWEBENGINEPROCESS_PATH=$R/lib/qt6/QtWebEngineProcess
export QTWEBENGINE_RESOURCES_PATH=$R/share/qt6/resources
export QTWEBENGINE_LOCALES_PATH=$R/share/qt6/translations/qtwebengine_locales
export QTWEBENGINE_CHROMIUM_FLAGS="--no-sandbox ${EXTRA_FLAGS}"
exec "$D/build/probe" "$@"

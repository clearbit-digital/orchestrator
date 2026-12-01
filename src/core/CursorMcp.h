#pragma once

#include <QString>

namespace CursorMcp {

QString projectRoot(const QString &cwd);
QString cursorConfigDir();
QString cursorDataDir();

QString approvalId(const QString &projectRoot, const QString &bridgePath, const QString &socketPath,
                   const QString &agentId, const QString &token);

bool installOrchestrator(const QString &cwd, const QString &bridgePath, const QString &socketPath,
                         const QString &agentId, const QString &token, const QString &cursorConfigDir,
                         const QString &cursorDataDir, QString *error);

bool installInBox(const QString &boxHome, const QString &bridgeInBox, QString *error);

}

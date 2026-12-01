#pragma once

// Isolation for unit tests that create the AppController: every path the app writes to
// (XDG data/config/runtime dirs, QSettings) points into a throwaway directory, and nothing
// starts background CLI sessions. Call isolateApp() before AppController::instance().

#include <QDir>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QtGlobal>

#include <sys/stat.h>

namespace TestEnv {

inline QString root()
{
    static QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/orch-unit-XXXXXX"));
    return dir.path();
}

inline void isolateApp()
{
    const QString r = root();
    for (const char *sub : {"data", "config", "cache", "run"})
        QDir().mkpath(r + QLatin1Char('/') + QLatin1String(sub));
    ::chmod(QFile::encodeName(r + QStringLiteral("/run")).constData(), 0700);
    qputenv("XDG_DATA_HOME", QFile::encodeName(r + QStringLiteral("/data")));
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(r + QStringLiteral("/config")));
    qputenv("XDG_CACHE_HOME", QFile::encodeName(r + QStringLiteral("/cache")));
    qputenv("XDG_RUNTIME_DIR", QFile::encodeName(r + QStringLiteral("/run")));
    // Settings go to INI files under the throwaway root. The native format can't be moved everywhere: on macOS it is
    // CFPreferences (~/Library/Preferences/com.orchestrator.Orchestrator.plist, the developer's real settings), which
    // setPath() leaves alone. The app opens its settings in the default format (AppController::m_settings).
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, r + QStringLiteral("/config"));
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, r + QStringLiteral("/config"));
    qunsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    // No basebox boxes unless a test brings its own (basebox_stub.py): the developer's own basebox is never used.
    if (!qEnvironmentVariableIsSet("ORCH_BASEBOX"))
        qputenv("ORCH_BASEBOX", "");
    QSettings s(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("Orchestrator"));
    if (!s.fileName().startsWith(r))
        qFatal("TestEnv: settings would go to %s, not the test root", qPrintable(s.fileName()));
    s.setValue(QStringLiteral("cmdUsage/autoRefresh"), false); // no hidden `cmd` sessions
    s.setValue(QStringLiteral("cursorUsage/autoRefresh"), false); // no Cursor usage requests
    s.setValue(QStringLiteral("notifications/desktop"), false); // no popups on the developer's desktop
    s.setValue(QStringLiteral("titles/enabled"), false); // no AI-title generator runs
    s.sync();
}

// Run git in `dir`; returns stdout (trimmed). Commits use a fixed identity.
inline QString git(const QString &dir, QStringList args)
{
    QProcess p;
    p.setWorkingDirectory(dir);
    args.prepend(QStringLiteral("user.name=t"));
    args.prepend(QStringLiteral("-c"));
    args.prepend(QStringLiteral("user.email=t@t"));
    args.prepend(QStringLiteral("-c"));
    p.start(QStringLiteral("git"), args);
    p.waitForFinished(30000);
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

// A fresh repository with one commit on `main`.
inline QString makeRepo(const QString &name)
{
    const QString dir = root() + QStringLiteral("/repos/") + name;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    git(dir, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
    git(dir, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("init")});
    return dir;
}

} // namespace TestEnv

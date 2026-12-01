#pragma once

#include <QByteArray>
#include <QString>

// The Codex and Cursor Agent sign-ins boxes share (Boxes.h). The user signs in once, on the host (`codex login`,
// `cursor-agent login`: the CLIs' own files); before a boxed agent starts, that login is copied into the box's home
// where the CLI looks for it, so every box (every project) uses the one account. The box can read it while it runs.
// Both CLIs refresh their tokens themselves and a refresh can retire the old refresh token, so whichever copy is
// fresher wins: a box's newer copy goes back to the host (and from there to the other boxes) — only when it is the
// same account, so a box can't put another account's login on the host or into other boxes.
namespace CliLogin {

// "codex" | "cursor"
QString hostPath(const QString &engine);       // the host CLI's own login file
QString homeRelative(const QString &engine);   // the same file under a home directory

struct Info {
    bool valid = false;
    QString account;   // whose login (Codex: account_id; Cursor: the token's subject)
    qint64 fresh = 0;  // later = newer (Codex: last_refresh; Cursor: the access token's expiry), ms since epoch
};
Info parse(const QString &engine, const QByteArray &data);

bool signedIn(const QString &engine);
// Whether the login file in `boxHome` is a valid sign-in (one made by hand in the box counts for that box alone).
bool signedInAt(const QString &engine, const QString &boxHome);

enum class Sync { None, ToBox, ToHost, Failed };
// Makes the host login and the one in `boxHome` (the box's home on the host) agree. Without a host login, nothing.
Sync sync(const QString &engine, const QString &boxHome, QString *error = nullptr);
// Signed out: the box's copy goes too when it is the host's account (`account`).
void removeFromHome(const QString &engine, const QString &boxHome, const QString &account);

} // namespace CliLogin

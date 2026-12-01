#pragma once

// The keys and tokens the agent CLIs sign in with, kept in files of their own (mode 0600) under a directory the app
// chooses, and turned into the environment variables each CLI reads. App-independent.

#include <QMap>
#include <QString>

class Credentials
{
public:
    // kinds: claude-account (a `claude setup-token` token), claude-apikey, cursor-apikey, openai-apikey
    explicit Credentials(const QString &dir);

    QString get(const QString &kind) const;
    // An empty value removes it. "" = saved, else why not.
    QString set(const QString &kind, const QString &value);
    bool has(const QString &kind) const { return !get(kind).isEmpty(); }

    // The environment variables for a CLI of `engine` (claude | cursor | codex; ollama needs none) to sign in with what is saved:
    // an account token wins over an API key unless `preferKey` is set.
    QMap<QString, QString> environmentFor(const QString &engine, bool preferKey = false) const;

    static QStringList kinds();

private:
    QString path(const QString &kind) const;
    QString m_dir;
};

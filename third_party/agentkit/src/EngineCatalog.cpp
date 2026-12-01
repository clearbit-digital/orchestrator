#include "EngineCatalog.h"

#include <QDir>
#include <QHash>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

namespace EngineCatalog {

QStringList engines()
{
    return {QStringLiteral("pi"), QStringLiteral("claude"), QStringLiteral("codex"), QStringLiteral("cursor"), QStringLiteral("ollama"), QStringLiteral("mlx")};
}

bool supported(const QString &engine)
{
    return runsPi(engine) || isClaudeCode(engine);
}

bool isClaudeCode(const QString &engine)
{
    return engine == QLatin1String("claude");
}

bool runsPi(const QString &engine)
{
    return engine == QLatin1String("pi") || engine == QLatin1String("ollama") || engine == QLatin1String("mlx");
}

QString label(const QString &engine)
{
    if (engine == QLatin1String("pi"))
        return QStringLiteral("Pi");
    if (engine == QLatin1String("codex"))
        return QStringLiteral("Codex");
    if (engine == QLatin1String("cursor"))
        return QStringLiteral("Cursor Agent");
    if (engine == QLatin1String("ollama"))
        return QStringLiteral("Ollama");
    if (engine == QLatin1String("mlx"))
        return QStringLiteral("MLX-Serve");
    return QStringLiteral("Claude Code");
}

QString programName(const QString &engine)
{
    if (runsPi(engine))
        return QStringLiteral("pi"); // ollama and MLX-Serve too: pi on their OpenAI-compatible API
    if (engine == QLatin1String("codex"))
        return QStringLiteral("codex");
    if (engine == QLatin1String("cursor"))
        return QStringLiteral("cursor-agent");
    return QStringLiteral("claude");
}

// Engines that are Claude Code pointed at a server on this machine.
static bool isLocalServer(const QString &engine)
{
    return engine == QLatin1String("ollama") || engine == QLatin1String("mlx");
}

static bool isBaseboxShim(const QString &path)
{
    // basebox's commands of other sandboxes are symlinks to its .shim (/run/basebox/commands/<command> -> .shim).
    return QFileInfo(path).canonicalFilePath().endsWith(QLatin1String("/.shim"));
}

QString findProgram(const QString &engine, const QString &overridePath)
{
    if (!overridePath.isEmpty())
        return QFileInfo(overridePath).isExecutable() ? overridePath : QString();
    QStringList names{programName(engine)};
    if (engine == QLatin1String("cursor"))
        names << QStringLiteral("agent");
    // Ollama / MLX-Serve are reached over this sandbox's loopback: a basebox shim would run the CLI in another box, with a
    // loopback of its own. Only a CLI that runs here.
    const bool here = isLocalServer(engine);
    const QString home = QDir::homePath();
    QStringList dirs = QString::fromLocal8Bit(qgetenv("PATH")).split(QLatin1Char(':'), Qt::SkipEmptyParts);
    dirs << home + QStringLiteral("/.local/bin") << home + QStringLiteral("/.claude/local") << home + QStringLiteral("/.cursor/bin")
         << home + QStringLiteral("/.pi/agent/bin");
    if (here && engine != QLatin1String("ollama") && engine != QLatin1String("mlx"))
        dirs << QStringLiteral("/opt/basebox/software/claude-code/.local/bin"); // basebox's Claude Code, when the box has it
    for (const QString &dir : std::as_const(dirs))
        for (const QString &n : std::as_const(names)) {
            const QString p = dir + QLatin1Char('/') + n;
            if (QFileInfo(p).isExecutable() && !QFileInfo(p).isDir() && !(here && isBaseboxShim(p)))
                return p;
        }
    return {};
}

QString notFoundText(const QString &engine)
{
    if (isLocalServer(engine) && !QStandardPaths::findExecutable(programName(engine)).isEmpty())
        return QStringLiteral("%1 needs Pi (`pi`) installed in this sandbox: the one here runs in another basebox "
                              "box, which can't reach %1").arg(label(engine));
    if (engine == QLatin1String("mlx") && mlxModels().isEmpty())
        return QStringLiteral("MLX-Serve is not answering at %1 (start it, or set MLX_SERVE_URL)").arg(mlxUrl());
    return QStringLiteral("%1 (`%2`) was not found in this sandbox").arg(label(engine), programName(engine));
}

QString ollamaUrl()
{
    // OLLAMA_HOST as the server reads it: [scheme://]host[:port], 0.0.0.0 meaning every interface.
    QString host = qEnvironmentVariable("OLLAMA_HOST").trimmed();
    if (host.isEmpty())
        return QStringLiteral("http://127.0.0.1:11434");
    if (!host.contains(QLatin1String("://")))
        host.prepend(QLatin1String("http://"));
    QUrl url(host);
    if (url.host().isEmpty() || url.host() == QLatin1String("0.0.0.0"))
        url.setHost(QStringLiteral("127.0.0.1"));
    if (url.port() < 0 && url.scheme() == QLatin1String("http"))
        url.setPort(11434);
    if (url.path() == QLatin1String("/"))
        url.setPath({});
    return url.toString(QUrl::StripTrailingSlash);
}

QStringList ollamaModels()
{
    // Pulled models are manifests/<registry>/<namespace>/<model>/<tag>; library models read as model:tag.
    QStringList roots;
    if (const QString env = qEnvironmentVariable("OLLAMA_MODELS"); !env.isEmpty())
        roots << env;
    else
        roots << QDir::homePath() + QStringLiteral("/.ollama/models") << QStringLiteral("/usr/share/ollama/.ollama/models")
              << QStringLiteral("/var/lib/ollama/.ollama/models");
    QStringList out;
    for (const QString &root : std::as_const(roots)) {
        const QDir manifests(root + QStringLiteral("/manifests"));
        QDirIterator it(manifests.path(), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QStringList parts = manifests.relativeFilePath(it.next()).split(QLatin1Char('/'));
            if (parts.size() < 4)
                continue;
            const QString tag = parts.takeLast();
            if (parts.at(0) == QLatin1String("registry.ollama.ai")) {
                parts.removeFirst();
                if (parts.at(0) == QLatin1String("library"))
                    parts.removeFirst();
            }
            const QString id = parts.join(QLatin1Char('/')) + QLatin1Char(':') + tag;
            if (!out.contains(id))
                out << id;
        }
        if (!out.isEmpty())
            break;
    }
    out.sort();
    return out;
}

QString mlxUrl()
{
    // MLX_SERVE_URL: [scheme://]host[:port]; 0.0.0.0 means every interface, i.e. here.
    QString host = qEnvironmentVariable("MLX_SERVE_URL").trimmed();
    if (host.isEmpty())
        return QStringLiteral("http://127.0.0.1:11234");
    if (!host.contains(QLatin1String("://")))
        host.prepend(QLatin1String("http://"));
    QUrl url(host);
    if (url.host().isEmpty() || url.host() == QLatin1String("0.0.0.0"))
        url.setHost(QStringLiteral("127.0.0.1"));
    if (url.port() < 0 && url.scheme() == QLatin1String("http"))
        url.setPort(11234);
    if (url.path() == QLatin1String("/"))
        url.setPath({});
    return url.toString(QUrl::StripTrailingSlash);
}

static QHash<QString, int> &contextWindows()
{
    static QHash<QString, int> windows;
    return windows;
}

int mlxContextWindow(const QString &model)
{
    mlxModels(); // fills the table
    return contextWindows().value(model, 0);
}

QStringList mlxModels()
{
    // Asked of the running server (GET /v1/models), briefly cached: the catalog is read on every UI refresh.
    static QString cachedUrl;
    static QStringList cached;
    static QElapsedTimer age;
    const QString url = mlxUrl();
    if (age.isValid() && age.elapsed() < 5000 && url == cachedUrl)
        return cached;
    QStringList out;
    {
        QNetworkAccessManager net;
        QNetworkReply *reply = net.get(QNetworkRequest(QUrl(url + QStringLiteral("/v1/models"))));
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(1500);
        loop.exec();
        if (reply->isFinished() && reply->error() == QNetworkReply::NoError) {
            const auto data = QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("data")).toArray();
            for (const auto &v : data) {
                const QJsonObject m = v.toObject();
                // Chat models only (the server also lists embedding models); the loaded one first.
                const auto caps = m.value(QStringLiteral("capabilities")).toArray();
                if (!caps.isEmpty() && !caps.contains(QStringLiteral("chat")))
                    continue;
                const QString id = m.value(QStringLiteral("id")).toString();
                if (id.isEmpty())
                    continue;
                contextWindows().insert(id, m.value(QStringLiteral("context_length")).toInt());
                if (m.value(QStringLiteral("loaded")).toBool())
                    out.prepend(id);
                else
                    out << id;
            }
        }
        reply->abort();
        reply->deleteLater();
    }
    cachedUrl = url;
    cached = out;
    age.restart();
    return out;
}

QStringList models(const QString &engine)
{
    if (engine == QLatin1String("pi"))
        return {QString()}; // "" = the model pi is set up with; any `provider/id` that `pi --list-models` shows can be typed in
    if (engine == QLatin1String("mlx"))
        return QStringList{QString()} + mlxModels(); // "" = the server's loaded model
    if (engine == QLatin1String("ollama")) {
        // "" = the first pulled model; some agentic coding models to pull when there are none.
        const QStringList pulled = ollamaModels();
        return QStringList{QString()} + (!pulled.isEmpty() ? pulled
                   : QStringList{QStringLiteral("qwen3-coder:30b"), QStringLiteral("gpt-oss:20b"), QStringLiteral("glm-4.7-flash")});
    }
    if (engine == QLatin1String("cursor"))
        return {QString(), QStringLiteral("auto"), QStringLiteral("composer-2.5"), QStringLiteral("claude-opus-5-5-high"),
                QStringLiteral("claude-sonnet-5-5-medium"), QStringLiteral("gpt-5.6-sol-high"), QStringLiteral("gemini-3.8-flash-medium")};
    if (engine == QLatin1String("codex"))
        return {QString(), QStringLiteral("gpt-5.5"), QStringLiteral("gpt-5.4"), QStringLiteral("gpt-5.4-mini"), QStringLiteral("gpt-5.3-codex"),
                QStringLiteral("gpt-5.2-codex")};
    return {QString(), QStringLiteral("opus"), QStringLiteral("sonnet"), QStringLiteral("haiku"), QStringLiteral("fable")};
}

QStringList effortLevels(const QString &engine, const QString &model)
{
    if (isLocalServer(engine))
        return {}; // a local model: no thinking levels to pick
    if (engine == QLatin1String("pi"))
        return {QStringLiteral("off"), QStringLiteral("minimal"), QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"),
                QStringLiteral("xhigh")};
    if (engine == QLatin1String("cursor") || isLocalServer(engine))
        return {}; // cursor: baked into the model id; ollama: Claude Code's effort is for Claude models
    if (engine == QLatin1String("codex"))
        return {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("xhigh")};
    if (model.contains(QLatin1String("haiku")))
        return {};
    return {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("xhigh"), QStringLiteral("max")};
}

QString defaultEffort(const QString &engine, const QString &model)
{
    const QStringList levels = effortLevels(engine, model);
    if (levels.isEmpty())
        return {};
    if (engine == QLatin1String("codex") || engine == QLatin1String("pi"))
        return QStringLiteral("medium");
    return QStringLiteral("high");
}

QStringList permissionModes(const QString &engine)
{
    // Pi asks nothing before it acts; "plan" leaves it only read-only tools.
    if (runsPi(engine))
        return {QStringLiteral("default"), QStringLiteral("plan")};
    if (engine == QLatin1String("cursor"))
        return {QStringLiteral("allowlist"), QStringLiteral("auto-review"), QStringLiteral("plan"), QStringLiteral("force")};
    if (engine == QLatin1String("codex"))
        return {QStringLiteral("untrusted"), QStringLiteral("on-failure"), QStringLiteral("on-request"), QStringLiteral("plan"), QStringLiteral("bypass")};
    return {QStringLiteral("default"), QStringLiteral("acceptEdits"), QStringLiteral("auto"), QStringLiteral("plan"), QStringLiteral("bypassPermissions")};
}

QString defaultPermissionMode(const QString &engine)
{
    if (engine == QLatin1String("cursor"))
        return QStringLiteral("allowlist");
    if (engine == QLatin1String("codex"))
        return QStringLiteral("untrusted");
    return QStringLiteral("default");
}

QVariantList describe()
{
    QVariantList out;
    for (const QString &engine : engines()) {
        QVariantList ms;
        for (const QString &m : models(engine))
            ms << QVariantMap{{QStringLiteral("id"), m},
                              {QStringLiteral("tier"), QString()},
                              {QStringLiteral("efforts"), effortLevels(engine, m)},
                              {QStringLiteral("defaultEffort"), defaultEffort(engine, m)}};
        out << QVariantMap{{QStringLiteral("engine"), engine},
                           {QStringLiteral("label"), label(engine)},
                           {QStringLiteral("supported"), supported(engine)},
                           {QStringLiteral("available"), supported(engine) && !findProgram(engine).isEmpty()},
                           {QStringLiteral("models"), ms},
                           {QStringLiteral("permissionModes"), permissionModes(engine)},
                           {QStringLiteral("defaultPermissionMode"), defaultPermissionMode(engine)}};
    }
    return out;
}

} // namespace EngineCatalog

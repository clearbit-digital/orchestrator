#include "CursorMcp.h"
#include "AgentUtil.h"

#include "Hashing.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QProcessEnvironment>

namespace CursorMcp {
namespace {

void setErr(QString *error, const QString &text)
{
    if (error)
        *error = text;
}

QByteArray jsonString(const QString &s)
{
    static const char hex[] = "0123456789abcdef";
    QByteArray out;
    out.append('"');
    const QByteArray u = s.toUtf8();
    for (int i = 0; i < u.size();) {
        const unsigned char c = static_cast<unsigned char>(u.at(i));
        if (c == '"' || c == '\\') {
            out.append('\\');
            out.append(char(c));
            ++i;
        } else if (c == '\b') {
            out.append("\\b");
            ++i;
        } else if (c == '\f') {
            out.append("\\f");
            ++i;
        } else if (c == '\n') {
            out.append("\\n");
            ++i;
        } else if (c == '\r') {
            out.append("\\r");
            ++i;
        } else if (c == '\t') {
            out.append("\\t");
            ++i;
        } else if (c < 0x20) {
            out.append("\\u00");
            out.append(hex[c >> 4]);
            out.append(hex[c & 0xf]);
            ++i;
        } else if (c == 0xE2 && i + 2 < u.size() && static_cast<unsigned char>(u.at(i + 1)) == 0x80
                   && (static_cast<unsigned char>(u.at(i + 2)) == 0xA8 || static_cast<unsigned char>(u.at(i + 2)) == 0xA9)) {
            out.append(static_cast<unsigned char>(u.at(i + 2)) == 0xA8 ? "\\u2028" : "\\u2029");
            i += 3;
        } else {
            int n = 1;
            if ((c & 0xE0) == 0xC0)
                n = 2;
            else if ((c & 0xF0) == 0xE0)
                n = 3;
            else if ((c & 0xF8) == 0xF0)
                n = 4;
            if (i + n > u.size())
                n = 1;
            out.append(u.mid(i, n));
            i += n;
        }
    }
    out.append('"');
    return out;
}

QByteArray serverObject(const QString &bridge, const QString &socket, const QString &agent, const QString &token, bool expanded)
{
    const QString sock = expanded ? socket : QStringLiteral("${env:ORCH_SOCKET}");
    const QString id = expanded ? agent : QStringLiteral("${env:ORCH_AGENT_ID}");
    const QString tok = expanded ? token : QStringLiteral("${env:ORCH_TOKEN}");
    return "{\"command\":" + jsonString(bridge) + ",\"args\":[\"mcp\"],\"env\":{"
           + "\"ORCH_SOCKET\":" + jsonString(sock) + ",\"ORCH_AGENT_ID\":" + jsonString(id) + ",\"ORCH_TOKEN\":" + jsonString(tok) + "}}";
}

const QString kAllow = QStringLiteral("Mcp(orchestrator:*)");

bool isWs(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

void skipWs(const QByteArray &s, int &i)
{
    while (i < s.size() && isWs(s.at(i)))
        ++i;
}

bool skipString(const QByteArray &s, int &i)
{
    if (i >= s.size() || s.at(i) != '"')
        return false;
    ++i;
    while (i < s.size()) {
        if (s.at(i) == '\\') {
            if (i + 1 >= s.size())
                return false;
            i += 2;
            continue;
        }
        if (s.at(i) == '"') {
            ++i;
            return true;
        }
        ++i;
    }
    return false;
}

bool skipValue(const QByteArray &s, int &i);

bool skipContainer(const QByteArray &s, int &i, char open, char close)
{
    if (i >= s.size() || s.at(i) != open)
        return false;
    ++i;
    skipWs(s, i);
    if (i < s.size() && s.at(i) == close) {
        ++i;
        return true;
    }
    for (;;) {
        if (open == '{') {
            if (!skipString(s, i))
                return false;
            skipWs(s, i);
            if (i >= s.size() || s.at(i) != ':')
                return false;
            ++i;
        }
        skipWs(s, i);
        if (!skipValue(s, i))
            return false;
        skipWs(s, i);
        if (i >= s.size())
            return false;
        if (s.at(i) == ',') {
            ++i;
            skipWs(s, i);
            continue;
        }
        if (s.at(i) == close) {
            ++i;
            return true;
        }
        return false;
    }
}

bool skipValue(const QByteArray &s, int &i)
{
    if (i >= s.size())
        return false;
    const char c = s.at(i);
    if (c == '"')
        return skipString(s, i);
    if (c == '{')
        return skipContainer(s, i, '{', '}');
    if (c == '[')
        return skipContainer(s, i, '[', ']');
    if (c == 't' || c == 'f' || c == 'n') {
        const char *lit = c == 't' ? "true" : c == 'f' ? "false" : "null";
        const int n = int(qstrlen(lit));
        if (s.mid(i, n) != QByteArray(lit))
            return false;
        i += n;
        return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        ++i;
        while (i < s.size()) {
            const char d = s.at(i);
            if ((d >= '0' && d <= '9') || d == '.' || d == 'e' || d == 'E' || d == '+' || d == '-')
                ++i;
            else
                break;
        }
        return true;
    }
    return false;
}

bool readString(const QByteArray &s, int &i, QString *out)
{
    const int start = i;
    if (!skipString(s, i))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray("[") + s.mid(start, i - start) + "]", &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray() || doc.array().isEmpty())
        return false;
    *out = doc.array().at(0).toString();
    return true;
}

struct KeyHit {
    bool ok = false;
    int count = 0;
    int valueBegin = -1;
    int valueEnd = -1;
    int close = -1;
};

KeyHit findKey(const QByteArray &s, int open, const QString &want)
{
    KeyHit hit;
    if (open < 0 || open >= s.size() || s.at(open) != '{')
        return hit;
    int i = open + 1;
    skipWs(s, i);
    if (i < s.size() && s.at(i) == '}') {
        hit.ok = true;
        hit.close = i;
        return hit;
    }
    for (;;) {
        skipWs(s, i);
        QString key;
        if (!readString(s, i, &key))
            return hit;
        skipWs(s, i);
        if (i >= s.size() || s.at(i) != ':')
            return hit;
        ++i;
        skipWs(s, i);
        const int begin = i;
        if (!skipValue(s, i))
            return hit;
        if (key == want) {
            ++hit.count;
            hit.valueBegin = begin;
            hit.valueEnd = i;
        }
        skipWs(s, i);
        if (i >= s.size())
            return hit;
        if (s.at(i) == '}') {
            hit.ok = true;
            hit.close = i;
            return hit;
        }
        if (s.at(i) != ',')
            return hit;
        ++i;
    }
}

int objectStart(const QByteArray &s)
{
    int i = 0;
    if (s.startsWith("\xEF\xBB\xBF"))
        i = 3;
    skipWs(s, i);
    return i < s.size() && s.at(i) == '{' ? i : -1;
}

bool ourBridge(const QString &command)
{
    return QFileInfo(command).fileName() == QLatin1String("orch-bridge");
}

bool patchMcp(const QString &path, const QByteArray &canonical, QString *error)
{
    QByteArray bytes;
    if (QFile::exists(path)) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            setErr(error, QStringLiteral("Couldn't read %1.").arg(path));
            return false;
        }
        bytes = f.readAll();
    }
    if (bytes.trimmed().isEmpty()) {
        bytes = "{\"mcpServers\":{\"orchestrator\":" + canonical + "}}\n";
        QString err;
        if (!AgentUtil::writeFileAtomic(path, bytes, &err)) {
            setErr(error, err);
            return false;
        }
        return true;
    }
    QJsonParseError perr;
    const QJsonDocument whole = QJsonDocument::fromJson(bytes, &perr);
    if (perr.error != QJsonParseError::NoError || !whole.isObject()) {
        setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
        return false;
    }
    const int root = objectStart(bytes);
    if (root < 0) {
        setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
        return false;
    }
    int end = root;
    if (!skipValue(bytes, end)) {
        setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
        return false;
    }
    int tail = end;
    skipWs(bytes, tail);
    if (tail != bytes.size()) {
        setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
        return false;
    }
    const KeyHit servers = findKey(bytes, root, QStringLiteral("mcpServers"));
    if (!servers.ok || servers.count > 1) {
        setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
        return false;
    }
    QByteArray next = bytes;
    if (servers.count == 0) {
        int j = servers.close - 1;
        while (j > root && isWs(next.at(j)))
            --j;
        const QByteArray insert = (next.at(j) == '{' ? QByteArray() : QByteArray(","))
                                   + "\"mcpServers\":{\"orchestrator\":" + canonical + "}";
        next.insert(servers.close, insert);
    } else {
        if (servers.valueBegin < 0 || servers.valueEnd > bytes.size() || bytes.at(servers.valueBegin) != '{') {
            setErr(error, QStringLiteral("%1 already has mcpServers in a form that can't be updated safely, so it was left unchanged.").arg(path));
            return false;
        }
        const KeyHit orch = findKey(bytes, servers.valueBegin, QStringLiteral("orchestrator"));
        if (!orch.ok || orch.count > 1) {
            setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
            return false;
        }
        if (orch.count == 1) {
            const QByteArray slice = bytes.mid(orch.valueBegin, orch.valueEnd - orch.valueBegin);
            if (slice == canonical) {
                return true;
            }
            QJsonParseError verr;
            const QJsonDocument value = QJsonDocument::fromJson(slice, &verr);
            if (verr.error != QJsonParseError::NoError || !value.isObject()) {
                setErr(error, QStringLiteral("%1 already has an orchestrator server that can't be updated safely, so it was left unchanged.").arg(path));
                return false;
            }
            const QString command = value.object().value(QStringLiteral("command")).toString();
            if (!ourBridge(command)) {
                setErr(error, QStringLiteral("%1 already defines an orchestrator server (%2). It was left unchanged.")
                                  .arg(path, command.isEmpty() ? QStringLiteral("not orch-bridge") : command));
                return false;
            }
            next.replace(orch.valueBegin, orch.valueEnd - orch.valueBegin, canonical);
        } else {
            int j = orch.close - 1;
            while (j > servers.valueBegin && isWs(next.at(j)))
                --j;
            const QByteArray insert = (next.at(j) == '{' ? QByteArray() : QByteArray(",")) + "\"orchestrator\":" + canonical;
            next.insert(orch.close, insert);
        }
    }
    if (!next.endsWith('\n'))
        next.append('\n');
    if (next == bytes)
        return true;
    QString err;
    if (!AgentUtil::writeFileAtomic(path, next, &err)) {
        setErr(error, err);
        return false;
    }
    return true;
}

QString projectSlug(const QString &path)
{
    QString out;
    bool dash = false;
    for (const QChar c : path) {
        const bool ok = (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
                        || (c >= QLatin1Char('a') && c <= QLatin1Char('z'));
        if (ok) {
            out += c;
            dash = false;
        } else if (!dash && !out.isEmpty()) {
            out += QLatin1Char('-');
            dash = true;
        }
    }
    if (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out;
}

bool patchApprovals(const QString &path, const QString &id, QString *error)
{
    QJsonArray ids;
    if (QFile::exists(path)) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            setErr(error, QStringLiteral("Couldn't read %1.").arg(path));
            return false;
        }
        const QByteArray bytes = f.readAll();
        if (!bytes.trimmed().isEmpty()) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
            if (err.error != QJsonParseError::NoError || !doc.isArray()) {
                setErr(error, QStringLiteral("%1 isn't a JSON array, so it was left unchanged.").arg(path));
                return false;
            }
            ids = doc.array();
        }
    }
    for (const QJsonValue &v : ids)
        if (v.toString() == id)
            return true;
    ids.append(id);
    QString err;
    if (!AgentUtil::writeFileAtomic(path, QJsonDocument(ids).toJson(QJsonDocument::Indented), &err)) {
        setErr(error, err);
        return false;
    }
    return true;
}

QStringList chainDirs(const QString &root, const QString &cwd)
{
    const QString r = QDir(root).absolutePath();
    const QString c = QDir(cwd).absolutePath();
    QStringList dirs{r};
    if (c == r || !c.startsWith(r + QLatin1Char('/')))
        return dirs;
    QString acc = r;
    for (const QString &part : c.mid(r.size() + 1).split(QLatin1Char('/'))) {
        if (part.isEmpty())
            continue;
        acc += QLatin1Char('/') + part;
        dirs << acc;
    }
    return dirs;
}

bool readJsonObject(const QString &path, QJsonObject *obj, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        setErr(error, QStringLiteral("Couldn't read %1.").arg(path));
        return false;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        setErr(error, QStringLiteral("%1 isn't strict JSON, so it was left unchanged.").arg(path));
        return false;
    }
    *obj = doc.object();
    return true;
}

bool allowArray(const QJsonObject &root, QJsonArray *allow, bool *present, QString *error, const QString &path)
{
    *present = false;
    *allow = QJsonArray();
    if (!root.contains(QStringLiteral("permissions")))
        return true;
    const QJsonValue perms = root.value(QStringLiteral("permissions"));
    if (!perms.isObject()) {
        setErr(error, QStringLiteral("%1 has permissions in a form that can't be updated safely, so it was left unchanged.").arg(path));
        return false;
    }
    const QJsonObject p = perms.toObject();
    if (!p.contains(QStringLiteral("allow")))
        return true;
    if (!p.value(QStringLiteral("allow")).isArray()) {
        setErr(error, QStringLiteral("%1 has permissions.allow in a form that can't be updated safely, so it was left unchanged.").arg(path));
        return false;
    }
    *present = true;
    *allow = p.value(QStringLiteral("allow")).toArray();
    return true;
}

QJsonArray unionAllow(QJsonArray allow, const QJsonArray &extra, bool withTeam)
{
    auto has = [](const QJsonArray &arr, const QString &s) {
        for (const QJsonValue &v : arr)
            if (v.toString() == s)
                return true;
        return false;
    };
    for (const QJsonValue &v : extra)
        if (v.isString() && !has(allow, v.toString()))
            allow.append(v.toString());
    if (withTeam && !has(allow, kAllow))
        allow.append(kAllow);
    return allow;
}

bool writeAllow(const QString &path, QJsonObject root, const QJsonArray &allow, const QJsonArray &denyFallback, QString *error)
{
    QJsonObject perms = root.value(QStringLiteral("permissions")).toObject();
    perms.insert(QStringLiteral("allow"), allow);
    if (!perms.value(QStringLiteral("deny")).isArray())
        perms.insert(QStringLiteral("deny"), denyFallback);
    root.insert(QStringLiteral("permissions"), perms);
    QString err;
    if (!AgentUtil::writeFileAtomic(path, QJsonDocument(root).toJson(QJsonDocument::Indented), &err)) {
        setErr(error, err);
        return false;
    }
    return true;
}

bool globalAllow(const QString &configDir, QJsonArray *allow, QJsonArray *deny, QString *error)
{
    const QString path = QDir(configDir).filePath(QStringLiteral("cli-config.json"));
    *deny = QJsonArray();
    if (!QFile::exists(path)) {
        *allow = QJsonArray{QStringLiteral("Shell(ls)")};
        return true;
    }
    QJsonObject root;
    if (!readJsonObject(path, &root, error))
        return false;
    bool present = false;
    if (!allowArray(root, allow, &present, error, path))
        return false;
    if (!present)
        *allow = QJsonArray();
    const QJsonObject perms = root.value(QStringLiteral("permissions")).toObject();
    if (perms.contains(QStringLiteral("deny"))) {
        if (!perms.value(QStringLiteral("deny")).isArray()) {
            setErr(error, QStringLiteral("%1 has permissions.deny in a form that can't be updated safely, so it was left unchanged.").arg(path));
            return false;
        }
        *deny = perms.value(QStringLiteral("deny")).toArray();
    }
    return true;
}

struct CliEdit {
    QString path;
    QJsonObject root;
    QJsonArray allow;
    QJsonArray denyFallback;
    bool create = false;
};

bool planCli(const QString &root, const QString &cwd, const QString &configDir, QList<CliEdit> *edits, QString *error)
{
    QJsonArray global;
    QJsonArray globalDeny;
    if (!globalAllow(configDir, &global, &globalDeny, error))
        return false;
    bool anyAllow = false;
    const QString rootCli = QDir(root).filePath(QStringLiteral(".cursor/cli.json"));
    QJsonObject rootObj;
    bool rootExists = false;
    for (const QString &dir : chainDirs(root, cwd)) {
        const QString path = QDir(dir).filePath(QStringLiteral(".cursor/cli.json"));
        if (!QFile::exists(path))
            continue;
        QJsonObject obj;
        if (!readJsonObject(path, &obj, error))
            return false;
        if (path == rootCli) {
            rootObj = obj;
            rootExists = true;
        }
        QJsonArray allow;
        bool present = false;
        if (!allowArray(obj, &allow, &present, error, path))
            return false;
        if (!present)
            continue;
        anyAllow = true;
        const QJsonArray desired = unionAllow(allow, dir == root ? global : QJsonArray(), true);
        const bool denyMissing = !obj.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("deny")).isArray();
        if (desired != allow || denyMissing)
            edits->append(CliEdit{path, obj, desired, dir == root ? globalDeny : QJsonArray(), false});
    }
    if (anyAllow)
        return true;
    const QJsonArray desired = unionAllow(QJsonArray(), global, true);
    if (!rootExists) {
        edits->append(CliEdit{rootCli, QJsonObject(), desired, globalDeny, true});
        return true;
    }
    QJsonArray allow;
    bool present = false;
    if (!allowArray(rootObj, &allow, &present, error, rootCli))
        return false;
    const bool denyMissing = !rootObj.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("deny")).isArray();
    if (allow != desired || denyMissing)
        edits->append(CliEdit{rootCli, rootObj, desired, globalDeny, false});
    return true;
}

QString envDir(const char *primary, const char *xdgName, const QString &fallback)
{
    const QByteArray primaryVal = qgetenv(primary).trimmed();
    if (!primaryVal.isEmpty())
        return QFile::decodeName(primaryVal);
    if (xdgName) {
        const QByteArray xdg = qgetenv(xdgName).trimmed();
        if (!xdg.isEmpty())
            return QDir(QFile::decodeName(xdg)).filePath(QStringLiteral("cursor"));
    }
    return QDir::homePath() + fallback;
}

} // namespace

QString projectRoot(const QString &cwd)
{
    const QString abs = QDir(cwd).absolutePath();
    QProcess git;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("GIT_DIR"));
    env.remove(QStringLiteral("GIT_WORK_TREE"));
    git.setProcessEnvironment(env);
    git.setProgram(QStringLiteral("git"));
    git.setArguments({QStringLiteral("-C"), abs, QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
    git.start();
    if (!git.waitForFinished(3000) || git.exitCode() != 0)
        return abs;
    const QString top = QString::fromUtf8(git.readAllStandardOutput()).trimmed();
    return top.isEmpty() ? abs : top;
}

QString cursorConfigDir()
{
    return envDir("CURSOR_CONFIG_DIR", "XDG_CONFIG_HOME", QStringLiteral("/.cursor"));
}

QString cursorDataDir()
{
    return envDir("CURSOR_DATA_DIR", nullptr, QStringLiteral("/.cursor"));
}

QString approvalId(const QString &root, const QString &bridgePath, const QString &socketPath, const QString &agentId, const QString &token)
{
    const QByteArray payload = "{\"path\":" + jsonString(root) + ",\"server\":" + serverObject(bridgePath, socketPath, agentId, token, true) + "}";
    const QByteArray hex = hashing::sha256(payload).toHex().left(16);
    return QStringLiteral("orchestrator-") + QString::fromLatin1(hex);
}

bool installOrchestrator(const QString &cwd, const QString &bridgePath, const QString &socketPath, const QString &agentId,
                         const QString &token, const QString &configDir, const QString &dataDir, QString *error)
{
    if (bridgePath.isEmpty() || socketPath.isEmpty() || agentId.isEmpty() || token.isEmpty()) {
        setErr(error, QStringLiteral("The team bridge isn't configured, so this orchestrator wasn't started."));
        return false;
    }
    const QString root = projectRoot(cwd);
    const QString cursorDir = QDir(root).filePath(QStringLiteral(".cursor"));
    if (!QDir().mkpath(cursorDir)) {
        setErr(error, QStringLiteral("Couldn't create %1.").arg(cursorDir));
        return false;
    }
    QLockFile lock(cursorDir + QStringLiteral("/orch-mcp.lock"));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(3000)) {
        setErr(error, QStringLiteral("Couldn't lock %1; another process is writing it.").arg(QDir(cursorDir).filePath(QStringLiteral("mcp.json"))));
        return false;
    }
    const QString slug = projectSlug(root);
    if (slug.isEmpty()) {
        setErr(error, QStringLiteral("Couldn't name Cursor's project directory for %1.").arg(root));
        return false;
    }
    const QByteArray canonical = serverObject(bridgePath, socketPath, agentId, token, false);
    const QString mcpPath = QDir(cursorDir).filePath(QStringLiteral("mcp.json"));
    const QString approvalPath = QDir(dataDir).filePath(QStringLiteral("projects/%1/mcp-approvals.json").arg(slug));
    const QString id = approvalId(root, bridgePath, socketPath, agentId, token);

    if (QFile::exists(approvalPath)) {
        QFile f(approvalPath);
        if (!f.open(QIODevice::ReadOnly)) {
            setErr(error, QStringLiteral("Couldn't read %1.").arg(approvalPath));
            return false;
        }
        const QByteArray bytes = f.readAll();
        if (!bytes.trimmed().isEmpty()) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
            if (err.error != QJsonParseError::NoError || !doc.isArray()) {
                setErr(error, QStringLiteral("%1 isn't a JSON array, so it was left unchanged.").arg(approvalPath));
                return false;
            }
        }
    }
    QList<CliEdit> edits;
    if (!planCli(root, cwd, configDir, &edits, error))
        return false;
    if (!patchMcp(mcpPath, canonical, error))
        return false;
    if (!patchApprovals(approvalPath, id, error))
        return false;
    for (const CliEdit &edit : edits) {
        QJsonObject obj = edit.root;
        if (edit.create)
            obj = QJsonObject();
        if (!writeAllow(edit.path, obj, edit.allow, edit.denyFallback, error))
            return false;
    }
    return true;
}

bool installInBox(const QString &boxHome, const QString &bridgeInBox, QString *error)
{
    if (boxHome.isEmpty() || bridgeInBox.isEmpty()) {
        setErr(error, QStringLiteral("The box's home or its bridge isn't known, so it has no hub tools."));
        return false;
    }
    const QString cursorDir = QDir(boxHome).filePath(QStringLiteral(".cursor"));
    if (!QDir().mkpath(cursorDir)) {
        setErr(error, QStringLiteral("Couldn't create %1.").arg(cursorDir));
        return false;
    }
    QLockFile lock(cursorDir + QStringLiteral("/orch-mcp.lock"));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(3000)) {
        setErr(error, QStringLiteral("Couldn't lock %1; another process is writing it.").arg(cursorDir));
        return false;
    }
    const QByteArray canonical = serverObject(bridgeInBox, QString(), QString(), QString(), false);
    if (!patchMcp(QDir(cursorDir).filePath(QStringLiteral("mcp.json")), canonical, error))
        return false;

    const QString cliPath = QDir(cursorDir).filePath(QStringLiteral("cli-config.json"));
    QJsonArray allow, deny;
    if (!globalAllow(cursorDir, &allow, &deny, error))
        return false;
    QJsonObject obj;
    if (QFile::exists(cliPath) && !readJsonObject(cliPath, &obj, error))
        return false;
    const QJsonArray desired = unionAllow(allow, QJsonArray(), true);
    const bool denyMissing = !obj.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("deny")).isArray();
    if (desired == allow && !denyMissing && QFile::exists(cliPath))
        return true;
    return writeAllow(cliPath, obj, desired, deny, error);
}

} // namespace CursorMcp

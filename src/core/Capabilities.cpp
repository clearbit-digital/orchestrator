#include "Capabilities.h"

#include "AgentUtil.h"
#include "BoxFs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>

namespace Capabilities {

namespace {

QString claudeDir()
{
    const QString env = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    return env.isEmpty() ? QDir::homePath() + QStringLiteral("/.claude") : env;
}

QString claudeJsonPath()
{
    const QString env = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    return env.isEmpty() ? QDir::homePath() + QStringLiteral("/.claude.json") : env + QStringLiteral("/.claude.json");
}

// A project's files may be a basebox box's (BoxFs.h): read beneath its folder only (no link out of it, no FIFO), capped,
// and nothing written there (no copy of a broken file). The host's own are read as they are.
constexpr qint64 kMaxBoxFile = 1024 * 1024;

QJsonObject readObject(const QString &path)
{
    if (BoxFs::boxControlled(path))
        return QJsonDocument::fromJson(BoxFs::readAll(path, kMaxBoxFile)).object();
    return QFileInfo::exists(path) ? AgentUtil::readJsonFile(path).object() : QJsonObject();
}

bool openFile(const QString &path, QFile *f)
{
    if (BoxFs::boxControlled(path))
        return BoxFs::openRead(path, f);
    f->setFileName(path);
    return f->open(QIODevice::ReadOnly);
}

struct McpEntry {
    QJsonObject config;
    QString source;
};

QJsonObject parseCodexMcp(const QString &path);

// Claude Code's precedence: the project's local settings over its .mcp.json over the user's servers.
QMap<QString, McpEntry> discoverMcp(const QString &cwd, const QString &root)
{
    QMap<QString, McpEntry> out;
    auto add = [&out](const QJsonObject &servers, const QString &source) {
        for (auto it = servers.begin(); it != servers.end(); ++it)
            if (it.value().isObject())
                out.insert(it.key(), {it.value().toObject(), source});
    };
    const QJsonObject cj = readObject(claudeJsonPath());
    add(cj.value(QStringLiteral("mcpServers")).toObject(), QStringLiteral("user"));
    QStringList dirs{root};
    if (!cwd.isEmpty() && cwd != root)
        dirs << cwd;
    for (const QString &d : dirs)
        if (!d.isEmpty())
            add(readObject(d + QStringLiteral("/.mcp.json")).value(QStringLiteral("mcpServers")).toObject(), QStringLiteral("project"));
    const QJsonObject projects = cj.value(QStringLiteral("projects")).toObject();
    for (const QString &d : dirs)
        if (!d.isEmpty())
            add(projects.value(d).toObject().value(QStringLiteral("mcpServers")).toObject(), QStringLiteral("project"));
    auto addCodex = [&out](const QString &path) {
        const QJsonObject servers = parseCodexMcp(path);
        for (auto it = servers.begin(); it != servers.end(); ++it)
            if (!out.contains(it.key()) && it.value().isObject())
                out.insert(it.key(), {it.value().toObject(), QStringLiteral("codex")});
    };
    addCodex(QDir::homePath() + QStringLiteral("/.codex/config.toml"));
    for (const QString &d : dirs)
        if (!d.isEmpty())
            addCodex(d + QStringLiteral("/.codex/config.toml"));
    return out;
}

QString mcpDetail(const QJsonObject &c)
{
    const QString url = c.value(QStringLiteral("url")).toString();
    if (!url.isEmpty())
        return url;
    QStringList parts{c.value(QStringLiteral("command")).toString()};
    for (const QJsonValue &a : c.value(QStringLiteral("args")).toArray())
        parts << a.toString();
    return parts.join(QLatin1Char(' ')).trimmed();
}

struct SkillEntry {
    QString id, name, description, source, path;
};

QString unquote(QString s)
{
    s = s.trimmed();
    if (s.size() >= 2 && ((s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"'))) || (s.startsWith(QLatin1Char('\'')) && s.endsWith(QLatin1Char('\'')))))
        s = s.mid(1, s.size() - 2);
    return s;
}

QJsonArray tomlArray(QString v)
{
    QJsonArray args;
    v = v.trimmed();
    if (v.startsWith(QLatin1Char('[')) && v.endsWith(QLatin1Char(']')))
        v = v.mid(1, v.size() - 2);
    QString cur;
    bool inQ = false;
    QChar q;
    auto push = [&] {
        if (!cur.trimmed().isEmpty())
            args.append(unquote(cur));
        cur.clear();
    };
    for (const QChar c : v) {
        if (inQ) {
            if (c == q)
                inQ = false;
            else
                cur += c;
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            inQ = true;
            q = c;
            continue;
        }
        if (c == QLatin1Char(',')) {
            push();
            continue;
        }
        cur += c;
    }
    push();
    return args;
}

QJsonObject parseCodexMcp(const QString &path)
{
    QFile f;
    if (!openFile(path, &f))
        return {};
    const QByteArray data = BoxFs::boxControlled(path) ? f.read(kMaxBoxFile) : f.readAll();
    QJsonObject servers;
    QString section;
    bool envTable = false;
    QJsonObject current;
    QJsonObject env;
    auto flush = [&] {
        if (section.isEmpty())
            return;
        if (!env.isEmpty())
            current.insert(QStringLiteral("env"), env);
        if (!current.isEmpty())
            servers.insert(section, current);
        current = {};
        env = {};
        envTable = false;
    };
    for (const QByteArray &raw : data.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            QString name = line.mid(1, line.size() - 2).trimmed();
            QString next;
            bool nextEnv = false;
            if (name.startsWith(QLatin1String("mcp_servers."))) {
                name = name.mid(12);
                if (name.endsWith(QLatin1String(".env"))) {
                    name.chop(4);
                    nextEnv = true;
                }
                next = unquote(name);
            }
            if (next != section)
                flush();
            section = next;
            envTable = nextEnv;
            continue;
        }
        if (section.isEmpty())
            continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed();
        const QString val = unquote(line.mid(eq + 1));
        if (envTable) {
            env.insert(key, val);
            continue;
        }
        if (key == QLatin1String("command") || key == QLatin1String("url"))
            current.insert(key, val);
        else if (key == QLatin1String("args"))
            current.insert(key, tomlArray(line.mid(eq + 1)));
        else if (key == QLatin1String("env") && val.startsWith(QLatin1Char('{')))
            for (const QJsonValue &a : tomlArray(val.mid(1, val.endsWith(QLatin1Char('}')) ? val.size() - 2 : val.size() - 1))) {
                const QString pair = a.toString();
                const int e2 = pair.indexOf(QLatin1Char('='));
                if (e2 > 0)
                    env.insert(pair.left(e2).trimmed(), unquote(pair.mid(e2 + 1)));
            }
    }
    flush();
    return servers;
}

// name / description of a SKILL.md's YAML front matter (a folded or literal block description is joined into one line).
void readFrontMatter(const QString &file, QString *name, QString *description)
{
    QFile f;
    if (!openFile(file, &f))
        return;
    const QStringList lines = QString::fromUtf8(f.read(16384)).split(QLatin1Char('\n'));
    if (lines.isEmpty() || lines.first().trimmed() != QLatin1String("---"))
        return;
    for (int i = 1; i < lines.size() && lines.at(i).trimmed() != QLatin1String("---"); ++i) {
        const QString line = lines.at(i);
        if (line.startsWith(QLatin1String("name:"))) {
            *name = unquote(line.mid(5));
        } else if (line.startsWith(QLatin1String("description:"))) {
            QString v = line.mid(12).trimmed();
            if (v == QLatin1String(">") || v == QLatin1String("|") || v == QLatin1String(">-") || v == QLatin1String("|-")) {
                v.clear();
                for (int j = i + 1; j < lines.size() && (lines.at(j).startsWith(QLatin1Char(' ')) || lines.at(j).trimmed().isEmpty()); ++j)
                    v += lines.at(j).trimmed() + QLatin1Char(' ');
            }
            *description = unquote(v).simplified();
        }
    }
}

void scanSkillDir(const QString &dir, const QString &source, const QString &idPrefix, QList<SkillEntry> *out, QSet<QString> *seen)
{
    // The skill folders: in a box's folder (BoxFs) only real directories, no symlink followed (it may lead anywhere).
    QStringList subs;
    if (BoxFs::boxControlled(dir)) {
        for (const BoxFs::Entry &e : BoxFs::list(dir))
            if (e.isDir)
                subs << e.name;
        std::sort(subs.begin(), subs.end());
    } else {
        subs = QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    }
    for (const QString &sub : std::as_const(subs)) {
        const QString path = dir + QLatin1Char('/') + sub;
        const QString file = path + QStringLiteral("/SKILL.md");
        if (!(BoxFs::boxControlled(file) ? BoxFs::isFile(file) : QFileInfo::exists(file)))
            continue;
        SkillEntry s;
        s.name = sub;
        readFrontMatter(file, &s.name, &s.description);
        if (s.name.isEmpty())
            s.name = sub;
        s.id = idPrefix + s.name;
        s.source = source;
        s.path = path;
        if (!seen->contains(s.id)) {
            seen->insert(s.id);
            *out << s;
        }
    }
}

QList<SkillEntry> discoverSkills(const QString &cwd, const QString &root)
{
    QList<SkillEntry> out;
    QSet<QString> seen;
    QStringList dirs{root};
    if (!cwd.isEmpty() && cwd != root)
        dirs << cwd;
    // Project skills shadow user ones of the same name, so they come first.
    for (const QString &d : dirs)
        if (!d.isEmpty())
            scanSkillDir(d + QStringLiteral("/.claude/skills"), QStringLiteral("project"), {}, &out, &seen);
    scanSkillDir(claudeDir() + QStringLiteral("/skills"), QStringLiteral("user"), {}, &out, &seen);
    // The skills of the user's claude.ai account, synced into <uuid>/ folders; Claude Code lists them as "anthropic-skills:<name>".
    const auto buckets = QDir(claudeDir() + QStringLiteral("/skills/synced")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &b : buckets)
        scanSkillDir(b.filePath(), QStringLiteral("claude.ai"), QStringLiteral("anthropic-skills:"), &out, &seen);
    // Command Code's own skill folders (their ids are the plain names; Claude Code doesn't read these).
    scanSkillDir(QDir::homePath() + QStringLiteral("/.commandcode/skills"), QStringLiteral("user"), {}, &out, &seen);
    for (const QString &d : dirs)
        if (!d.isEmpty())
            scanSkillDir(d + QStringLiteral("/.commandcode/skills"), QStringLiteral("project"), {}, &out, &seen);
    for (const QString &d : dirs)
        if (!d.isEmpty()) {
            scanSkillDir(d + QStringLiteral("/.codex/skills"), QStringLiteral("project"), {}, &out, &seen);
            scanSkillDir(d + QStringLiteral("/.agents/skills"), QStringLiteral("project"), {}, &out, &seen);
        }
    scanSkillDir(QDir::homePath() + QStringLiteral("/.codex/skills"), QStringLiteral("user"), {}, &out, &seen);
    scanSkillDir(QDir::homePath() + QStringLiteral("/.agents/skills"), QStringLiteral("user"), {}, &out, &seen);
    return out;
}

QStringList cleanIds(const QVariant &v)
{
    QStringList out;
    for (const QString &s : v.toStringList()) {
        const QString t = s.trimmed();
        if (!t.isEmpty() && !out.contains(t))
            out << t;
    }
    return out;
}

} // namespace

QVariantMap catalog(const QString &cwd, const QString &root)
{
    QVariantList mcp;
    const auto servers = discoverMcp(cwd, root);
    for (auto it = servers.begin(); it != servers.end(); ++it)
        mcp << QVariantMap{{QStringLiteral("id"), it.key()}, {QStringLiteral("name"), it.key()},
                           {QStringLiteral("source"), it->source}, {QStringLiteral("detail"), mcpDetail(it->config)}};
    QVariantList skills;
    skills << QVariantMap{{QStringLiteral("id"), QString::fromLatin1(kBuiltinSkills)},
                          {QStringLiteral("name"), QStringLiteral("Built-in skills")},
                          {QStringLiteral("description"), QStringLiteral("The skills that come with Claude Code: code-review, simplify, loop, schedule, claude-api, …")},
                          {QStringLiteral("source"), QStringLiteral("claude code")},
                          {QStringLiteral("path"), QString()}};
    for (const SkillEntry &s : discoverSkills(cwd, root))
        skills << QVariantMap{{QStringLiteral("id"), s.id}, {QStringLiteral("name"), s.id}, {QStringLiteral("description"), s.description},
                              {QStringLiteral("source"), s.source}, {QStringLiteral("path"), s.path}};
    return {{QStringLiteral("mcp"), mcp}, {QStringLiteral("skills"), skills}};
}

QJsonObject mcpServerConfigs(const QStringList &names, const QString &cwd, const QString &root)
{
    QJsonObject out;
    const auto servers = discoverMcp(cwd, root);
    for (const QString &n : names)
        if (servers.contains(n))
            out.insert(n, servers.value(n).config);
    return out;
}

QString skillPath(const QString &id, const QString &cwd, const QString &root)
{
    for (const SkillEntry &s : discoverSkills(cwd, root))
        if (s.id == id)
            return s.path;
    return {};
}

QVariantMap resolve(const QList<QVariantMap> &layers)
{
    QVariantMap out;
    for (const QString &category : {QStringLiteral("mcp"), QStringLiteral("skills")}) {
        QStringList list; // nothing chooses: none
        for (const QVariantMap &layer : layers) {
            if (!layer.contains(category))
                continue;
            list = cleanIds(layer.value(category));
            break;
        }
        if (!list.contains(QLatin1String(kAll)))
            out.insert(category, list);
    }
    return out;
}

QVariantMap sanitize(const QVariantMap &caps)
{
    QVariantMap out;
    for (const QString &category : {QStringLiteral("mcp"), QStringLiteral("skills")})
        if (caps.contains(category))
            out.insert(category, cleanIds(caps.value(category)));
    return out;
}

} // namespace Capabilities

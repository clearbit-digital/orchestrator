#include "ModelCaps.h"
#include <QVariantMap>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QRegularExpression>
#include <QStandardPaths>

namespace ModelCaps {

namespace {

const QStringList kNoXhigh = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("max")};
const QStringList kLmh = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};

QStringList claudeEfforts(const QString &modelIn)
{
    const QString m = modelIn.toLower();
    if (m.isEmpty())
        return kAllEfforts; // Claude Code's default model is a current-generation one
    if (m.contains(QLatin1String("haiku"))) {
        static const QRegularExpression gen(QStringLiteral("haiku-(\\d+)"));
        const auto gm = gen.match(m);
        if ((!gm.hasMatch() && m != QLatin1String("haiku")) || (gm.hasMatch() && gm.captured(1).toInt() < 5))
            return {};
    } else if (m.contains(QLatin1String("sonnet-4-5")) || m.contains(QLatin1String("sonnet-4-0"))
        || m.contains(QLatin1String("3-7")) || m.contains(QLatin1String("3-5")) || m.contains(QLatin1String("opus-4-1"))
        || m.contains(QLatin1String("opus-4-0")) || m == QLatin1String("claude-opus-4") || m == QLatin1String("claude-sonnet-4"))
        return {};
    if (m.contains(QLatin1String("opus-4-5")))
        return kLmh;
    if (m.contains(QLatin1String("opus-4-6")) || m.contains(QLatin1String("sonnet-4-6")))
        return kNoXhigh;
    // fable, mythos, opus (5.5/5/4.8/4.7, alias), sonnet (5.5/5, alias), haiku (5.5 and the alias), opusplan, best, …
    return kAllEfforts;
}

// Snapshot of Command Code 1.66's table (used if the installed bundle can't be parsed).
const QHash<QString, QStringList> &cmdSnapshot()
{
    static const QStringList all = kAllEfforts;
    static const QStringList x4 = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("xhigh")};
    static const QStringList hm = {QStringLiteral("high"), QStringLiteral("max")};
    static const QStringList lhm = {QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")};
    static const QHash<QString, QStringList> t = {
        {QStringLiteral("claude-sonnet-5"), all}, {QStringLiteral("claude-sonnet-4-6"), all}, {QStringLiteral("claude-fable-5-1"), all},
        {QStringLiteral("claude-fable-5"), all}, {QStringLiteral("claude-opus-5-5"), all}, {QStringLiteral("claude-opus-5"), all},
        {QStringLiteral("claude-opus-4-8"), all}, {QStringLiteral("claude-opus-4-7"), all},
        {QStringLiteral("deepseek/deepseek-v4-pro"), hm}, {QStringLiteral("deepseek/deepseek-v4-flash"), hm},
        {QStringLiteral("deepseek/deepseek-v4-flash-vision-exp"), hm}, {QStringLiteral("deepseek/deepseek-v4-flash-fast"), lhm},
        {QStringLiteral("deepseek/deepseek-v4.1-flash"), lhm}, {QStringLiteral("moonshotai/kimi-k3"), lhm},
        {QStringLiteral("zai-org/glm-5.3"), lhm}, {QStringLiteral("z-ai/glm-5.3-flash"), lhm}, {QStringLiteral("z-ai/glm-5.3-flashx"), lhm},
        {QStringLiteral("zai-org/glm-5.2"), hm}, {QStringLiteral("stealth/space-bunny-alpha"), kLmh},
        {QStringLiteral("minimaxai/minimax-m3"), kLmh}, {QStringLiteral("minimax/minimax-m3-free"), kLmh},
        {QStringLiteral("stepfun/step-5-preview"), kLmh}, {QStringLiteral("xai/grok-4.5"), kLmh}, {QStringLiteral("xai/grok-4.6"), x4},
        {QStringLiteral("xai/grok-4.7"), x4}, {QStringLiteral("gpt-5.5"), x4}, {QStringLiteral("gpt-5.4"), x4},
        {QStringLiteral("gpt-5.4-mini"), kLmh}};
    return t;
}

QString g_cmdTableSource;

// The installed Command Code's bundle, "" if it isn't installed.
QString installedCmdBundle()
{
    QString exe = QStandardPaths::findExecutable(QStringLiteral("cmd"));
    if (exe.isEmpty())
        exe = QStandardPaths::findExecutable(QStringLiteral("command-code"));
    if (exe.isEmpty())
        return {};
    QFile f(QFileInfo(QFileInfo(exe).canonicalFilePath()).absolutePath() + QStringLiteral("/cli.mjs"));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// The model Command Code runs on when the app passes no --model: the one its /model picked
// (~/.commandcode/config.json), else its built-in default (the bundle's DEFAULT_MODEL).
QString cmdDefaultModel()
{
    QFile f(QDir::homePath() + QStringLiteral("/.commandcode/config.json"));
    if (f.open(QIODevice::ReadOnly)) {
        const QString m = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("model")).toString().trimmed();
        if (!m.isEmpty() && m.compare(QLatin1String("default"), Qt::CaseInsensitive) != 0)
            return m;
    }
    return QStringLiteral("deepseek/deepseek-v4-flash");
}

} // namespace

// Best-effort read of Command Code's model -> efforts table. Its bundle is minified, so we look
// for the shape  <id>=["low",…]  and  new Map([["model",<id>],…])  rather than for variable names.
// Entries share a named constant (["model",$c]) or carry the list inline (["model",["low","medium","xhigh"]]).
QHash<QString, QStringList> parseCmdModelTable(const QString &s)
{
    QHash<QString, QStringList> out;
    // The map entry  ["deepseek/deepseek-v4-pro",<const>]  (the id also appears earlier, e.g. in an enum object).
    static const QRegularExpression anchorRe(QStringLiteral("\\[\"deepseek/deepseek-v4-pro\",[A-Za-z_$]"));
    const int anchor = int(anchorRe.match(s).capturedStart());
    if (anchor < 0)
        return out;
    const int mapStart = int(s.lastIndexOf(QStringLiteral("new Map([["), anchor));
    const int mapEnd = int(s.indexOf(QStringLiteral("]])"), anchor));
    if (mapStart < 0 || mapEnd < 0 || mapStart < anchor - 20000)
        return out;
    // Effort-list constants defined shortly before the map.
    QHash<QString, QStringList> consts;
    static const QRegularExpression constRe(QString::fromLatin1(R"re(([A-Za-z_$][\w$]*)=\[((?:"(?:low|medium|high|xhigh|max)",?)+)\])re"));
    auto it = constRe.globalMatch(s.mid(qMax(0, mapStart - 4000), 4000));
    while (it.hasNext()) {
        const auto m = it.next();
        QStringList levels = m.captured(2).remove(QLatin1Char('"')).split(QLatin1Char(','), Qt::SkipEmptyParts);
        consts.insert(m.captured(1), levels);
    }
    static const QRegularExpression identRe(QString::fromLatin1(R"re(\["([^"]+)",([A-Za-z_$][\w$]*)\])re"));
    static const QRegularExpression inlineRe(QString::fromLatin1(R"re(\["([^"]+)",\[((?:"(?:low|medium|high|xhigh|max)",?)+)\]\])re"));
    const QString region = s.mid(mapStart, mapEnd - mapStart + 3);
    auto eit = identRe.globalMatch(region);
    while (eit.hasNext()) {
        const auto m = eit.next();
        if (consts.contains(m.captured(2)))
            out.insert(m.captured(1).toLower(), consts.value(m.captured(2)));
    }
    auto iit = inlineRe.globalMatch(region);
    while (iit.hasNext()) {
        const auto m = iit.next();
        QStringList levels = m.captured(2).remove(QLatin1Char('"')).split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (!levels.isEmpty())
            out.insert(m.captured(1).toLower(), levels);
    }
    return out;
}

namespace {

const QHash<QString, QStringList> &cmdTable()
{
    static QMutex mutex;
    static QHash<QString, QStringList> table;
    static bool loaded = false;
    QMutexLocker lock(&mutex);
    if (!loaded) {
        loaded = true;
        const QString bundle = installedCmdBundle();
        table = bundle.isEmpty() ? QHash<QString, QStringList>() : parseCmdModelTable(bundle);
        g_cmdTableSource = table.size() >= 5 ? QStringLiteral("installed") : bundle.isEmpty() ? QStringLiteral("none") : QStringLiteral("snapshot");
        if (g_cmdTableSource == QLatin1String("snapshot"))
            qWarning("Command Code's model table could not be read from its bundle (it changed shape); using the built-in snapshot");
        if (table.size() < 5)
            table = cmdSnapshot();
    }
    return table;
}

} // namespace

QString cmdTableSource()
{
    cmdTable();
    return g_cmdTableSource;
}

QStringList effortLevels(const QString &engine, const QString &model)
{
    if (engine == QLatin1String("cursor"))
        return {}; // Cursor bakes the effort into the model id (claude-opus-5-5-high, gpt-5.6-sol-xhigh, …)
    if (engine == QLatin1String("ollama"))
        return {}; // Claude Code's effort is for Claude models
    if (engine == QLatin1String("opencode"))
        return {}; // OpenCode picks its own reasoning effort
    if (engine == QLatin1String("codex"))
        return {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("xhigh")};
    if (engine == QLatin1String("cmd")) {
        const QString m = model.trimmed().isEmpty() ? cmdDefaultModel() : model.trimmed();
        const QHash<QString, QStringList> &table = cmdTable();
        const QString key = m.toLower();
        if (const auto exact = table.constFind(key); exact != table.cend())
            return exact.value();
        if (key.contains(QLatin1Char('/')))
            return {};
        QStringList found;
        for (auto it = table.cbegin(); it != table.cend(); ++it) {
            const int slash = int(it.key().lastIndexOf(QLatin1Char('/')));
            if ((slash < 0 ? it.key() : it.key().mid(slash + 1)) != key)
                continue;
            if (!found.isEmpty() && found != it.value())
                return {};
            found = it.value();
        }
        return found;
    }
    return claudeEfforts(model.trimmed());
}

QString defaultEffort(const QString &engine, const QString &model)
{
    const QStringList levels = effortLevels(engine, model);
    if (levels.isEmpty())
        return {};
    if (engine == QLatin1String("codex"))
        return levels.contains(QStringLiteral("medium")) ? QStringLiteral("medium") : levels.first();
    if (engine != QLatin1String("cmd") && (model.contains(QLatin1String("opus-5-5")) || model == QLatin1String("opus")) && levels.contains(QStringLiteral("medium")))
        return QStringLiteral("medium");
    return levels.contains(QStringLiteral("high")) ? QStringLiteral("high") : levels.last();
}

QString clampEffort(const QString &engine, const QString &model, const QString &effort)
{
    const QString e = effort.trimmed().toLower();
    if (e.isEmpty())
        return {};
    const QStringList levels = effortLevels(engine, model);
    if (levels.isEmpty())
        return {};
    if (levels.contains(e))
        return e;
    const int want = int(kAllEfforts.indexOf(e));
    QString best;
    for (const QString &l : levels)
        if (kAllEfforts.indexOf(l) <= want)
            best = l;
    return best.isEmpty() ? levels.first() : best;
}


// ---------------------------------------------------------------------------
// Claude auto permission mode
// ---------------------------------------------------------------------------

namespace {
QHash<QString, bool> &autoModeTable()
{
    static QHash<QString, bool> t;
    return t;
}
} // namespace

void learnClaudeModels(const QVariantList &models)
{
    for (const QVariant &v : models) {
        const QVariantMap m = v.toMap();
        const bool ok = m.value(QStringLiteral("supportsAutoMode")).toBool();
        for (const char *k : {"value", "resolvedModel"}) {
            const QString id = m.value(QLatin1String(k)).toString().toLower();
            if (!id.isEmpty())
                autoModeTable().insert(id, ok);
        }
    }
}

bool claudeSupportsAutoMode(const QString &modelIn)
{
    QString model = modelIn.trimmed().toLower();
    model.remove(QStringLiteral("[1m]"));
    if (model.isEmpty())
        model = QStringLiteral("default");
    const auto it = autoModeTable().constFind(model);
    if (it != autoModeTable().constEnd())
        return it.value();
    if (model.contains(QLatin1String("haiku")))
        return false;
    // claude-<family>-<major>-<minor>: 4.5 and older don't support it
    static const QRegularExpression ver(QStringLiteral("(\\d+)-(\\d+)(?:-\\d{8})?$"));
    if (const auto m = ver.match(model); m.hasMatch()) {
        const int major = m.captured(1).toInt(), minor = m.captured(2).toInt();
        if (major < 4 || (major == 4 && minor < 6))
            return false;
    }
    return true; // aliases (default, opus, sonnet, fable) and newer models
}

QString translatePermissionMode(const QString &mode, const QString &fromEngine, const QString &engine, const QString &model)
{
    // Cursor has no prompts: "ask before edits" becomes its closest mode, allowlist (edits, allow-listed commands).
    static const QHash<QString, QString> toCursor = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                     {QStringLiteral("default"), QStringLiteral("allowlist")},
                                                     {QStringLiteral("ask"), QStringLiteral("allowlist")},
                                                     {QStringLiteral("untrusted"), QStringLiteral("allowlist")},
                                                     {QStringLiteral("acceptEdits"), QStringLiteral("allowlist")},
                                                     {QStringLiteral("accept-edits"), QStringLiteral("allowlist")},
                                                     {QStringLiteral("on-failure"), QStringLiteral("allowlist")},
                                                     {QStringLiteral("auto"), QStringLiteral("auto-review")},
                                                     {QStringLiteral("on-request"), QStringLiteral("auto-review")},
                                                     {QStringLiteral("bypassPermissions"), QStringLiteral("force")},
                                                     {QStringLiteral("yolo"), QStringLiteral("force")},
                                                     {QStringLiteral("bypass"), QStringLiteral("force")}};
    static const QHash<QString, QString> cursorToClaude = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                           {QStringLiteral("allowlist"), QStringLiteral("acceptEdits")},
                                                           {QStringLiteral("auto-review"), QStringLiteral("auto")},
                                                           {QStringLiteral("force"), QStringLiteral("bypassPermissions")}};
    static const QStringList codexModes{QStringLiteral("untrusted"), QStringLiteral("on-failure"), QStringLiteral("on-request"),
                                        QStringLiteral("plan"), QStringLiteral("bypass")};
    static const QHash<QString, QString> toCodex = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                    {QStringLiteral("default"), QStringLiteral("untrusted")},
                                                    {QStringLiteral("ask"), QStringLiteral("untrusted")},
                                                    {QStringLiteral("allowlist"), QStringLiteral("on-failure")},
                                                    {QStringLiteral("acceptEdits"), QStringLiteral("on-failure")},
                                                    {QStringLiteral("accept-edits"), QStringLiteral("on-failure")},
                                                    {QStringLiteral("auto"), QStringLiteral("on-request")},
                                                    {QStringLiteral("auto-review"), QStringLiteral("on-request")},
                                                    {QStringLiteral("bypassPermissions"), QStringLiteral("bypass")},
                                                    {QStringLiteral("yolo"), QStringLiteral("bypass")},
                                                    {QStringLiteral("force"), QStringLiteral("bypass")}};
    static const QHash<QString, QString> codexToClaude = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                          {QStringLiteral("untrusted"), QStringLiteral("default")},
                                                          {QStringLiteral("on-failure"), QStringLiteral("acceptEdits")},
                                                          {QStringLiteral("on-request"), QStringLiteral("auto")},
                                                          {QStringLiteral("bypass"), QStringLiteral("bypassPermissions")}};
    static const QHash<QString, QString> toOpenCode = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                       {QStringLiteral("default"), QStringLiteral("allow")},
                                                       {QStringLiteral("ask"), QStringLiteral("allow")},
                                                       {QStringLiteral("allowlist"), QStringLiteral("allow")},
                                                       {QStringLiteral("acceptEdits"), QStringLiteral("allow")},
                                                       {QStringLiteral("accept-edits"), QStringLiteral("allow")},
                                                       {QStringLiteral("auto"), QStringLiteral("allow")},
                                                       {QStringLiteral("auto-review"), QStringLiteral("allow")},
                                                       {QStringLiteral("untrusted"), QStringLiteral("allow")},
                                                       {QStringLiteral("on-failure"), QStringLiteral("allow")},
                                                       {QStringLiteral("on-request"), QStringLiteral("allow")},
                                                       {QStringLiteral("bypassPermissions"), QStringLiteral("allow")},
                                                       {QStringLiteral("yolo"), QStringLiteral("allow")},
                                                       {QStringLiteral("force"), QStringLiteral("allow")},
                                                       {QStringLiteral("bypass"), QStringLiteral("allow")}};
    static const QHash<QString, QString> openCodeToClaude = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                             {QStringLiteral("allow"), QStringLiteral("auto")}};
    if (engine == QLatin1String("opencode")) {
        if (fromEngine == QLatin1String("opencode"))
            return mode == QLatin1String("plan") ? mode : QStringLiteral("allow");
        if (fromEngine == QLatin1String("cursor"))
            return toOpenCode.value(cursorToClaude.value(mode));
        if (fromEngine == QLatin1String("codex"))
            return toOpenCode.value(codexToClaude.value(mode));
        return toOpenCode.value(mode, QStringLiteral("allow"));
    }
    if (fromEngine == QLatin1String("opencode"))
        return translatePermissionMode(openCodeToClaude.value(mode), QStringLiteral("claude"), engine, model);
    if (engine == QLatin1String("cursor")) {
        if (fromEngine == QLatin1String("cursor"))
            return QStringList{QStringLiteral("allowlist"), QStringLiteral("auto-review"), QStringLiteral("plan"), QStringLiteral("force")}.contains(mode) ? mode : QString();
        if (fromEngine == QLatin1String("codex"))
            return toCursor.value(codexToClaude.value(mode));
        return toCursor.value(mode);
    }
    if (engine == QLatin1String("codex")) {
        if (fromEngine == QLatin1String("codex"))
            return codexModes.contains(mode) ? mode : QString();
        if (fromEngine == QLatin1String("cursor"))
            return toCodex.value(cursorToClaude.value(mode));
        return toCodex.value(mode);
    }
    if (fromEngine == QLatin1String("cursor"))
        return translatePermissionMode(cursorToClaude.value(mode), QStringLiteral("claude"), engine, model);
    if (fromEngine == QLatin1String("codex"))
        return translatePermissionMode(codexToClaude.value(mode), QStringLiteral("claude"), engine, model);
    static const QHash<QString, QString> toCmd = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                  {QStringLiteral("default"), QStringLiteral("ask")},
                                                  {QStringLiteral("acceptEdits"), QStringLiteral("accept-edits")},
                                                  {QStringLiteral("auto"), QStringLiteral("accept-edits")},
                                                  {QStringLiteral("bypassPermissions"), QStringLiteral("yolo")}};
    static const QHash<QString, QString> toClaude = {{QStringLiteral("plan"), QStringLiteral("plan")},
                                                     {QStringLiteral("ask"), QStringLiteral("default")},
                                                     {QStringLiteral("accept-edits"), QStringLiteral("acceptEdits")},
                                                     {QStringLiteral("yolo"), QStringLiteral("bypassPermissions")}};
    const bool toCmdEngine = engine == QLatin1String("cmd");
    const bool fromCmdEngine = fromEngine == QLatin1String("cmd");
    if (toCmdEngine)
        return fromCmdEngine ? (toClaude.contains(mode) ? mode : QString()) : toCmd.value(mode);
    const QString m = fromCmdEngine ? toClaude.value(mode) : (toCmd.contains(mode) ? mode : QString());
    return m == QLatin1String("auto") && !claudeSupportsAutoMode(model) ? QStringLiteral("acceptEdits") : m;
}

qint64 claudeContextWindowGuess(const QString &modelIn)
{
    const QString model = modelIn.trimmed().toLower();
    if (model.contains(QLatin1String("[1m]")))
        return 1000000;
    if (model.startsWith(QLatin1String("claude-3")))   // claude-3-5-haiku-…, claude-3-opus-…: the date would parse as a version
        return 200000;
    static const QRegularExpression ver(QStringLiteral("-(\\d+)(?:-(\\d+))?(?:-\\d{8})?$"));
    if (const auto m = ver.match(model); m.hasMatch()) {
        const int major = m.captured(1).toInt(), minor = m.captured(2).toInt();
        if (major < 4 || (major == 4 && minor < 6))
            return 200000;
    }
    return 1000000; // aliases (default, opus, sonnet, haiku, fable: Haiku 5.5 has 1M) and newer models
}

} // namespace ModelCaps

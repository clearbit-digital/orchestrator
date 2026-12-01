#include "Backlogs.h"

#include "AgentUtil.h"
#include "EngineCatalog.h"
#include "AppController.h"
#include "Handover.h"
#include "OrchestrationHub.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

#include <memory>

static QString cleanEngine(const QString &engine)
{
    return engine == QLatin1String("cmd") || engine == QLatin1String("cursor") || engine == QLatin1String("codex")
                   || engine == QLatin1String("opencode") || engine == QLatin1String("ollama")
               ? engine
               : QStringLiteral("claude");
}

Backlogs::Backlogs(AppController *app)
    : QObject(app)
    , m_app(app)
{
    load();
}

QString Backlogs::dir() const
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
    const QString d = base + QStringLiteral("/backlogs");
    QDir().mkpath(d);
    return d;
}

void Backlogs::load()
{
    // Taken over live from another instance (Handover.h): running items keep running.
    const bool liveHandover = Handover::incoming() && Handover::incoming()->live;
    m_backlogs.clear();
    QDirIterator it(dir(), {QStringLiteral("*.json")}, QDir::Files);
    while (it.hasNext()) {
        QString problem;
        const QJsonObject o = AgentUtil::readJsonFile(it.next(), &problem).object();
        if (!problem.isEmpty())
            QTimer::singleShot(0, m_app, [app = m_app, problem] { emit app->notify(QStringLiteral("A backlog file was damaged"), problem, {}, QStringLiteral("error")); });
        Backlog b;
        bool migrated = false;
        b.id = o.value(QStringLiteral("id")).toString();
        if (b.id.isEmpty())
            continue;
        b.name = o.value(QStringLiteral("name")).toString();
        b.description = o.value(QStringLiteral("description")).toString();
        b.projectPath = o.value(QStringLiteral("projectPath")).toString();
        b.expertId = o.value(QStringLiteral("expertId")).toString();
        b.mode = o.value(QStringLiteral("mode")).toString(QStringLiteral("fresh"));
        b.concurrency = qBound(1, o.value(QStringLiteral("concurrency")).toInt(1), 8);
        if (o.contains(QStringLiteral("engine")))
            b.engine = cleanEngine(o.value(QStringLiteral("engine")).toString());
        else if (!b.expertId.isEmpty()) { // experts used to carry the engine: keep the one this backlog's expert had
            b.engine = cleanEngine(AgentUtil::readJsonFile(m_app->workspace()->expertDir(b.expertId) + QStringLiteral("/expert.json")).object().value(QStringLiteral("engine")).toString());
            migrated = true;
        }
        b.model = o.value(QStringLiteral("model")).toString();
        b.effort = o.value(QStringLiteral("effort")).toString();
        b.running = liveHandover && o.value(QStringLiteral("running")).toBool(); // else never restarts on its own ("Resume all" does)
        b.resumeOnRestart = !liveHandover && o.value(QStringLiteral("running")).toBool();
        b.singleAgentId = o.value(QStringLiteral("singleAgentId")).toString();
        for (const auto &v : o.value(QStringLiteral("items")).toArray()) {
            const QJsonObject io = v.toObject();
            Item i;
            i.id = io.value(QStringLiteral("id")).toString();
            i.title = io.value(QStringLiteral("title")).toString();
            i.details = io.value(QStringLiteral("details")).toString();
            i.status = io.value(QStringLiteral("status")).toString(QStringLiteral("todo"));
            i.agentId = io.value(QStringLiteral("agentId")).toString();
            i.proposedBy = io.value(QStringLiteral("proposedBy")).toString();
            i.resumeAgentId = io.value(QStringLiteral("resumeAgentId")).toString();
            i.stoppedAgentId = io.value(QStringLiteral("stoppedAgentId")).toString();
            if (i.status == QLatin1String("running") && !liveHandover) {
                i.status = QStringLiteral("todo"); // interrupted by an app restart: continues in its session when run again
                i.resumeAgentId = i.agentId;
            }
            i.result = io.value(QStringLiteral("result")).toString();
            i.attempts = io.value(QStringLiteral("attempts")).toInt();
            i.updatedAt = QDateTime::fromString(io.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);
            b.items << i;
        }
        if (migrated)
            save(b); // the expert may be re-saved without its engine before this backlog is saved again
        m_backlogs << b;
    }
    std::sort(m_backlogs.begin(), m_backlogs.end(), [](const Backlog &a, const Backlog &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
}

void Backlogs::save(const Backlog &b) const
{
    QJsonArray items;
    for (const Item &i : b.items)
        items << QJsonObject{{QStringLiteral("id"), i.id},           {QStringLiteral("title"), i.title},
                             {QStringLiteral("details"), i.details}, {QStringLiteral("status"), i.status},
                             {QStringLiteral("agentId"), i.agentId}, {QStringLiteral("result"), i.result},
                             {QStringLiteral("attempts"), i.attempts}, {QStringLiteral("updatedAt"), i.updatedAt.toString(Qt::ISODate)},
                             {QStringLiteral("resumeAgentId"), i.resumeAgentId}, {QStringLiteral("stoppedAgentId"), i.stoppedAgentId},
                             {QStringLiteral("proposedBy"), i.proposedBy}};
    const QJsonObject o{{QStringLiteral("id"), b.id},
                        {QStringLiteral("name"), b.name},
                        {QStringLiteral("description"), b.description},
                        {QStringLiteral("projectPath"), b.projectPath},
                        {QStringLiteral("expertId"), b.expertId},
                        {QStringLiteral("mode"), b.mode},
                        {QStringLiteral("concurrency"), b.concurrency},
                        {QStringLiteral("engine"), b.engine},
                        {QStringLiteral("model"), b.model},
                        {QStringLiteral("effort"), b.effort},
                        {QStringLiteral("running"), b.running || b.resumeOnRestart},
                        {QStringLiteral("singleAgentId"), b.singleAgentId},
                        {QStringLiteral("items"), items}};
    QString err;
    if (!AgentUtil::writeFileAtomic(dir() + QLatin1Char('/') + b.id + QStringLiteral(".json"), QJsonDocument(o).toJson(), &err))
        emit m_app->notify(QStringLiteral("Couldn't save the backlog"), err, {}, QStringLiteral("error"));
}

Backlogs::Backlog *Backlogs::find(const QString &id)
{
    for (auto &b : m_backlogs)
        if (b.id == id)
            return &b;
    return nullptr;
}

const Backlogs::Backlog *Backlogs::find(const QString &id) const
{
    for (const auto &b : m_backlogs)
        if (b.id == id)
            return &b;
    return nullptr;
}

Backlogs::Item *Backlogs::findItem(Backlog &b, const QString &itemId)
{
    for (auto &i : b.items)
        if (i.id == itemId)
            return &i;
    return nullptr;
}

QStringList Backlogs::agentIds(const QString &id) const
{
    QStringList out;
    auto addId = [&out](const QString &a) {
        if (!a.isEmpty() && !out.contains(a))
            out << a;
    };
    if (const Backlog *b = find(id)) {
        addId(b->singleAgentId);
        for (const Item &it : b->items) {
            addId(it.agentId);
            addId(it.resumeAgentId);
            addId(it.stoppedAgentId);
        }
    }
    for (const Agent *a : m_app->agents()->agents())
        if (a->backlogId() == id)
            addId(a->id());
    return out;
}

QString Backlogs::resolve(const QString &idOrName) const
{
    for (const auto &b : m_backlogs)
        if (b.id == idOrName || b.name.compare(idOrName, Qt::CaseInsensitive) == 0)
            return b.id;
    return {};
}

QVariantMap Backlogs::itemMap(const Item &i)
{
    return {{QStringLiteral("id"), i.id},           {QStringLiteral("title"), i.title},   {QStringLiteral("details"), i.details},
            {QStringLiteral("status"), i.status},   {QStringLiteral("agentId"), i.agentId}, {QStringLiteral("result"), i.result},
            {QStringLiteral("attempts"), i.attempts}, {QStringLiteral("updatedAt"), i.updatedAt}, {QStringLiteral("proposedBy"), i.proposedBy}};
}

QVariantMap Backlogs::summary(const Backlog &b) const
{
    QVariantMap counts{{QStringLiteral("proposed"), 0}, {QStringLiteral("todo"), 0}, {QStringLiteral("running"), 0},
                       {QStringLiteral("done"), 0}, {QStringLiteral("failed"), 0}, {QStringLiteral("skipped"), 0}};
    for (const Item &i : b.items)
        counts[i.status] = counts.value(i.status).toInt() + 1;
    const int proposed = counts.value(QStringLiteral("proposed")).toInt();
    const QVariantMap e = m_app->workspace()->expert(b.expertId);
    return {{QStringLiteral("id"), b.id},
            {QStringLiteral("name"), b.name},
            {QStringLiteral("description"), b.description},
            {QStringLiteral("projectPath"), b.projectPath},
            {QStringLiteral("expertId"), b.expertId},
            {QStringLiteral("expertName"), e.value(QStringLiteral("name")).toString()},
            {QStringLiteral("mode"), b.mode},
            {QStringLiteral("concurrency"), b.concurrency},
            {QStringLiteral("engine"), b.engine},
            {QStringLiteral("model"), b.model},
            {QStringLiteral("effort"), b.effort},
            {QStringLiteral("running"), b.running},
            {QStringLiteral("active"), counts.value(QStringLiteral("running")).toInt()},
            {QStringLiteral("counts"), counts},
            {QStringLiteral("total"), int(b.items.size()) - proposed}};
}

QVariantList Backlogs::backlogs() const
{
    QVariantList out;
    for (const auto &b : m_backlogs)
        out << summary(b);
    return out;
}

QStringList Backlogs::runningAgentIds() const
{
    QStringList out;
    for (const auto &b : m_backlogs)
        for (const Item &i : b.items)
            if (i.status == QLatin1String("running") && !i.agentId.isEmpty())
                out << i.agentId;
    return out;
}

QVariantMap Backlogs::backlog(const QString &id) const
{
    const Backlog *b = find(id);
    return b ? summary(*b) : QVariantMap();
}

QVariantList Backlogs::items(const QString &id) const
{
    QVariantList out;
    if (const Backlog *b = find(id))
        for (const Item &i : b->items)
            out << itemMap(i);
    return out;
}

void Backlogs::changed(const Backlog &b)
{
    save(b);
    emit itemsChanged(b.id);
    emit backlogsChanged();
}

QString Backlogs::createBacklog(const QVariantMap &m)
{
    Backlog b;
    b.name = m.value(QStringLiteral("name")).toString().trimmed();
    if (b.name.isEmpty())
        return {};
    b.id = QStringLiteral("bl-") + QUuid::createUuid().toString(QUuid::Id128).left(8);
    b.description = m.value(QStringLiteral("description")).toString().trimmed();
    b.projectPath = m_app->workspace()->projectFor(m.value(QStringLiteral("projectPath"), m_app->defaultCwd()).toString());
    b.expertId = m.value(QStringLiteral("expertId")).toString();
    b.mode = m.value(QStringLiteral("mode")).toString() == QLatin1String("single") ? QStringLiteral("single") : QStringLiteral("fresh");
    b.concurrency = qBound(1, m.value(QStringLiteral("concurrency"), 1).toInt(), 8);
    b.engine = cleanEngine(m.value(QStringLiteral("engine")).toString());
    b.model = m.value(QStringLiteral("model")).toString().trimmed();
    b.effort = m.value(QStringLiteral("effort")).toString();
    m_backlogs << b;
    changed(b);
    return b.id;
}

void Backlogs::updateBacklog(const QString &id, const QVariantMap &c)
{
    Backlog *b = find(id);
    if (!b)
        return;
    if (c.contains(QStringLiteral("name")) && !c.value(QStringLiteral("name")).toString().trimmed().isEmpty())
        b->name = c.value(QStringLiteral("name")).toString().trimmed();
    if (c.contains(QStringLiteral("description")))
        b->description = c.value(QStringLiteral("description")).toString().trimmed();
    if (c.contains(QStringLiteral("expertId")))
        b->expertId = c.value(QStringLiteral("expertId")).toString();
    if (c.contains(QStringLiteral("engine")) && cleanEngine(c.value(QStringLiteral("engine")).toString()) != b->engine) {
        b->engine = cleanEngine(c.value(QStringLiteral("engine")).toString());
        b->model.clear(); // the other engine's models don't apply
        b->effort.clear();
    }
    if (c.contains(QStringLiteral("model")))
        b->model = c.value(QStringLiteral("model")).toString().trimmed();
    if (c.contains(QStringLiteral("effort")))
        b->effort = c.value(QStringLiteral("effort")).toString();
    if (c.contains(QStringLiteral("projectPath")))
        b->projectPath = m_app->workspace()->projectFor(c.value(QStringLiteral("projectPath")).toString());
    if (c.contains(QStringLiteral("mode")))
        b->mode = c.value(QStringLiteral("mode")).toString() == QLatin1String("single") ? QStringLiteral("single") : QStringLiteral("fresh");
    if (c.contains(QStringLiteral("concurrency")))
        b->concurrency = qBound(1, c.value(QStringLiteral("concurrency")).toInt(), 8);
    changed(*b);
    if (b->running)
        pump(id);
}

void Backlogs::deleteBacklog(const QString &id)
{
    for (int i = 0; i < m_backlogs.size(); ++i)
        if (m_backlogs[i].id == id) {
            m_backlogs.removeAt(i);
            QFile::remove(dir() + QLatin1Char('/') + id + QStringLiteral(".json"));
            emit backlogsChanged();
            return;
        }
}

int Backlogs::addItems(const QString &id, const QVariantList &list)
{
    Backlog *b = find(id);
    return b ? add(*b, list, {}) : 0;
}

int Backlogs::proposeFromAgent(const QString &id, const QVariantList &list, const QString &agentName)
{
    Backlog *b = find(id);
    const int n = b ? add(*b, list, agentName.isEmpty() ? QStringLiteral("an agent") : agentName) : 0;
    if (n)
        emit m_app->notify(QStringLiteral("%1 proposed %2 backlog item%3").arg(b->items.last().proposedBy).arg(n).arg(n == 1 ? QString() : QStringLiteral("s")),
                           QStringLiteral("\"%1\" — approve them on the Backlogs page").arg(b->name), {}, QStringLiteral("attention"));
    return n;
}

int Backlogs::add(Backlog &b, const QVariantList &list, const QString &proposedBy)
{
    int n = 0;
    for (const QVariant &v : list) {
        Item i;
        if (v.typeId() == QMetaType::QString) {
            i.title = v.toString().trimmed();
        } else {
            const QVariantMap m = v.toMap();
            i.title = m.value(QStringLiteral("title")).toString().trimmed();
            i.details = m.value(QStringLiteral("details")).toString().trimmed();
        }
        if (i.title.isEmpty())
            continue;
        i.id = QStringLiteral("it%1").arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
        i.updatedAt = QDateTime::currentDateTime();
        if (!proposedBy.isEmpty()) {
            i.status = QStringLiteral("proposed");
            i.proposedBy = proposedBy;
        }
        b.items << i;
        ++n;
    }
    if (n) {
        changed(b);
        if (b.running)
            pump(b.id);
    }
    return n;
}

void Backlogs::approveItem(const QString &id, const QString &itemId)
{
    Backlog *b = find(id);
    Item *i = b ? findItem(*b, itemId) : nullptr;
    if (!i || i->status != QLatin1String("proposed"))
        return;
    i->status = QStringLiteral("todo");
    i->updatedAt = QDateTime::currentDateTime();
    changed(*b);
    if (b->running)
        pump(id);
}

int Backlogs::approveAll(const QString &id)
{
    Backlog *b = find(id);
    if (!b)
        return 0;
    int n = 0;
    for (Item &i : b->items)
        if (i.status == QLatin1String("proposed")) {
            i.status = QStringLiteral("todo");
            i.updatedAt = QDateTime::currentDateTime();
            ++n;
        }
    if (n) {
        changed(*b);
        if (b->running)
            pump(id);
    }
    return n;
}

void Backlogs::rejectItem(const QString &id, const QString &itemId)
{
    Backlog *b = find(id);
    if (!b)
        return;
    if (b->items.removeIf([&](const Item &i) { return i.id == itemId && i.status == QLatin1String("proposed"); }))
        changed(*b);
}

int Backlogs::rejectAll(const QString &id)
{
    Backlog *b = find(id);
    if (!b)
        return 0;
    const int n = int(b->items.removeIf([](const Item &i) { return i.status == QLatin1String("proposed"); }));
    if (n)
        changed(*b);
    return n;
}

void Backlogs::updateItem(const QString &id, const QString &itemId, const QVariantMap &c)
{
    Backlog *b = find(id);
    Item *i = b ? findItem(*b, itemId) : nullptr;
    if (!i)
        return;
    if (c.contains(QStringLiteral("title")))
        i->title = c.value(QStringLiteral("title")).toString().trimmed();
    if (c.contains(QStringLiteral("details")))
        i->details = c.value(QStringLiteral("details")).toString().trimmed();
    if (c.contains(QStringLiteral("status")) && i->status != QLatin1String("running"))
        i->status = c.value(QStringLiteral("status")).toString();
    i->updatedAt = QDateTime::currentDateTime();
    changed(*b);
}

void Backlogs::removeItem(const QString &id, const QString &itemId)
{
    Backlog *b = find(id);
    if (!b)
        return;
    b->items.removeIf([&](const Item &i) { return i.id == itemId && i.status != QLatin1String("running"); });
    changed(*b);
}

void Backlogs::moveItem(const QString &id, const QString &itemId, int toIndex)
{
    Backlog *b = find(id);
    if (!b)
        return;
    for (int i = 0; i < b->items.size(); ++i)
        if (b->items[i].id == itemId) {
            b->items.move(i, qBound(0, toIndex, int(b->items.size()) - 1));
            changed(*b);
            return;
        }
}

void Backlogs::reattachRunning()
{
    for (const Backlog &b : std::as_const(m_backlogs))
        for (const Item &i : b.items)
            if (i.status == QLatin1String("running"))
                if (Agent *a = m_app->agentById(i.agentId)) {
                    a->setProperty("backlogItemId", i.id);
                    attach(b.id, i.id, a);
                }
    for (const Backlog &b : std::as_const(m_backlogs))
        if (b.running)
            QTimer::singleShot(0, this, [this, id = b.id] { pump(id); }); // free slots get their next item
}

int Backlogs::interruptedCount() const
{
    int n = 0;
    for (const Backlog &b : m_backlogs)
        for (const Item &i : b.items)
            n += !i.resumeAgentId.isEmpty() && m_app->agentById(i.resumeAgentId);
    return n;
}

QStringList Backlogs::resumeInterrupted()
{
    QStringList ids;
    for (Backlog &b : m_backlogs) {
        bool any = false;
        for (Item &i : b.items) {
            if (i.resumeAgentId.isEmpty())
                continue;
            if (!m_app->agentById(i.resumeAgentId)) {
                i.resumeAgentId.clear(); // its session is gone: the item runs from scratch next time
                continue;
            }
            ids << i.resumeAgentId;
            launch(b, i);
            any = true;
        }
        if (b.resumeOnRestart) {
            b.resumeOnRestart = false;
            b.running = true;
            pump(b.id);
        } else if (any) {
            changed(b);
        }
    }
    emit backlogsChanged();
    return ids;
}

void Backlogs::retryItem(const QString &id, const QString &itemId)
{
    updateItem(id, itemId, {{QStringLiteral("status"), QStringLiteral("todo")}});
    if (Backlog *b = find(id); b && b->running)
        pump(id);
}

void Backlogs::skipItem(const QString &id, const QString &itemId)
{
    updateItem(id, itemId, {{QStringLiteral("status"), QStringLiteral("skipped")}});
}

void Backlogs::start(const QString &id)
{
    Backlog *b = find(id);
    if (!b)
        return;
    b->running = true;
    emit backlogsChanged();
    pump(id);
}

void Backlogs::pause(const QString &id)
{
    Backlog *b = find(id);
    if (!b)
        return;
    b->running = false; // items already running finish; nothing new starts
    emit backlogsChanged();
}

void Backlogs::stop(const QString &id)
{
    Backlog *b = find(id);
    if (!b)
        return;
    b->running = false;
    QList<Agent *> agents;
    for (Item &i : b->items) {
        if (i.status != QLatin1String("running"))
            continue;
        // Back to to-do first, so the agent stopping isn't taken for a failure.
        i.status = QStringLiteral("todo");
        i.updatedAt = QDateTime::currentDateTime();
        if (Agent *a = m_app->agentById(i.agentId)) {
            i.stoppedAgentId = a->id();
            agents << a;
        }
    }
    changed(*b);
    for (Agent *a : std::as_const(agents))
        a->stop();
}

void Backlogs::runItem(const QString &id, const QString &itemId)
{
    Backlog *b = find(id);
    Item *i = b ? findItem(*b, itemId) : nullptr;
    if (!i || i->status == QLatin1String("running") || i->status == QLatin1String("proposed"))
        return;
    launch(*b, *i);
}

void Backlogs::pump(const QString &id)
{
    Backlog *b = find(id);
    if (!b || !b->running)
        return;
    if (b->mode == QLatin1String("single")) {
        const Agent *a = m_app->agentById(b->singleAgentId);
        if (a && a->property("backlogCompacting").toBool())
            return; // its context is being compacted; compactThenPump() continues afterwards
    }
    int running = 0;
    for (const Item &i : b->items)
        if (i.status == QLatin1String("running"))
            ++running;
    const int capacity = b->mode == QLatin1String("single") ? 1 : b->concurrency;
    for (Item &i : b->items) {
        if (running >= capacity)
            break;
        if (i.status != QLatin1String("todo"))
            continue;
        launch(*b, i);
        ++running;
    }
    bool open = false;
    for (const Item &i : b->items)
        if (i.status == QLatin1String("todo") || i.status == QLatin1String("running"))
            open = true;
    if (!open) {
        b->running = false;
        emit backlogsChanged();
        emit m_app->notify(QStringLiteral("Backlog \"%1\" finished").arg(b->name), QString(), {}, QStringLiteral("success"));
    }
}

QString Backlogs::itemPrompt(const Backlog &b, const Item &it) const
{
    QString text = QStringLiteral("You are working through the backlog \"%1\"").arg(b.name);
    if (!b.description.isEmpty())
        text += QStringLiteral(" (%1)").arg(b.description);
    text += QStringLiteral(".\n\n## Item: %1\n").arg(it.title);
    if (!it.details.isEmpty())
        text += it.details + QLatin1Char('\n');
    text += QStringLiteral("\nComplete this item fully. When you are done, end your turn with a short report: what you produced (file paths), "
                           "how you verified it, and anything left open.");
    return text;
}

void Backlogs::launch(Backlog &b, Item &it)
{
    const QString backlogId = b.id;
    const QString itemId = it.id;
    if (!it.resumeAgentId.isEmpty() || !it.stoppedAgentId.isEmpty()) {
        // Interrupted by an app restart or stopped by the user: pick up in the same session (no re-run from scratch).
        const bool restart = !it.resumeAgentId.isEmpty();
        Agent *prev = m_app->agentById(restart ? it.resumeAgentId : it.stoppedAgentId);
        it.resumeAgentId.clear();
        it.stoppedAgentId.clear();
        if (prev && !prev->isBusy()) {
            it.status = QStringLiteral("running");
            it.updatedAt = QDateTime::currentDateTime();
            it.agentId = prev->id();
            prev->setProperty("backlogItemId", itemId);
            if (b.mode == QLatin1String("single"))
                b.singleAgentId = prev->id();
            attach(backlogId, itemId, prev);
            applyRunSettings(b, prev);
            if (!prev->isAlive())
                prev->resume();
            prev->send(restart ? AppController::restartContinueNote()
                               : QStringLiteral("(You were stopped before finishing this item. Continue where you left off; "
                                                "if you were waiting on something, check its status first.)"));
            changed(b);
            return;
        }
    }
    it.status = QStringLiteral("running");
    it.attempts += 1;
    it.result.clear();
    it.updatedAt = QDateTime::currentDateTime();

    Agent *agent = nullptr;
    if (b.mode == QLatin1String("single")) {
        agent = m_app->agentById(b.singleAgentId);
        if (agent && !agent->isBusy()) {
            applyRunSettings(b, agent);
            if (!agent->isAlive())
                agent->resume(); // e.g. restored after an app restart: same session
            it.agentId = agent->id();
            agent->setProperty("backlogItemId", itemId);
            attach(backlogId, itemId, agent);
            agent->send(itemPrompt(b, it));
            changed(b);
            return;
        }
    }

    const QVariantMap e = m_app->workspace()->expert(b.expertId);
    Agent::Options o;
    o.engine = b.engine;
    o.role = QStringLiteral("standalone");
    o.model = b.model;
    o.effort = b.effort;
    o.permissionMode = m_app->defaultPermissionMode(o.engine, QStringLiteral("worker"));
    o.cwd = b.projectPath;
    const QString base = e.value(QStringLiteral("name")).toString().isEmpty() ? b.name : e.value(QStringLiteral("name")).toString();
    o.name = b.mode == QLatin1String("single") ? base : QStringLiteral("%1 · %2").arg(base, it.title.left(28));
    o.expertId = b.expertId;
    o.backlogId = b.id;
    o.task = itemPrompt(b, it);
    QVariantMap worktree;
    if (e.value(QStringLiteral("isolation")).toString() == QLatin1String("worktree")) {
        worktree = m_app->workspace()->planWorktree(o.cwd, it.title.left(24));
        if (worktree.value(QStringLiteral("ok")).toBool()) {
            o.cwd = worktree.value(QStringLiteral("path")).toString();
            o.worktreePath = worktree.value(QStringLiteral("worktree")).toString();
            o.worktreeBranch = worktree.value(QStringLiteral("branch")).toString();
        } else {
            worktree.clear(); // not a git repository: work in the project itself
        }
    }
    // With a worktree, the agent starts once git has created it (off the GUI thread).
    agent = m_app->spawn(o, /*start=*/worktree.isEmpty());
    if (agent && !worktree.isEmpty()) {
        agent->setStatus(QStringLiteral("starting"), QStringLiteral("Creating its git worktree…"));
        QPointer<Agent> guard(agent);
        m_app->workspace()->createWorktree(worktree, [guard](const QVariantMap &wt) {
            if (!guard)
                return;
            if (wt.value(QStringLiteral("ok")).toBool())
                guard->start();
            else
                guard->setError(QStringLiteral("Couldn't create a git worktree: %1").arg(wt.value(QStringLiteral("error")).toString()));
        });
    }
    if (!agent) {
        it.status = QStringLiteral("failed");
        it.result = QStringLiteral("Could not start the agent.");
        changed(b);
        return;
    }
    it.agentId = agent->id();
    agent->setProperty("backlogItemId", itemId);
    if (b.mode == QLatin1String("single"))
        b.singleAgentId = agent->id();
    attach(backlogId, itemId, agent);
    if (agent->status() == QLatin1String("error")) // failed synchronously (e.g. CLI missing)
        QTimer::singleShot(0, this, [this, backlogId, itemId, err = agent->lastError()] { onAgentFailed(backlogId, itemId, err); });
    changed(b);
}

void Backlogs::applyRunSettings(const Backlog &b, Agent *agent)
{
    // The backlog's model / effort for an agent it reuses (a new one gets them when it is spawned).
    if (!b.model.isEmpty() && agent->model() != b.model)
        agent->setModel(b.model);
    if (!b.effort.isEmpty() && agent->effort() != b.effort)
        agent->setEffort(b.effort);
}

void Backlogs::attach(const QString &backlogId, const QString &, Agent *agent)
{
    if (agent->property("backlogAttached").toBool())
        return; // one set of connections per agent (single mode reuses it across items)
    agent->setProperty("backlogAttached", true);
    QPointer<Agent> guard(agent);
    connect(agent, &Agent::turnFinished, this, [this, backlogId, guard](const QString &finalText) {
        if (guard)
            onAgentTurn(backlogId, guard->property("backlogItemId").toString(), guard, finalText);
    });
    connect(agent, &Agent::statusChanged, this, [this, backlogId, guard] {
        if (!guard)
            return;
        if (m_app->isShuttingDown())
            return; // quitting is not a failure: the item resumes after the restart
        if (guard->status() == QLatin1String("error")) {
            onAgentFailed(backlogId, guard->property("backlogItemId").toString(), guard->lastError());
            return;
        }
        // Went idle/stopped without finishing a turn (interrupted, killed): don't hold the slot forever.
        if (guard->status() == QLatin1String("idle") || guard->status() == QLatin1String("stopped"))
            QTimer::singleShot(1500, this, [this, backlogId, guard] {
                if (guard && !guard->isBusy())
                    onAgentFailed(backlogId, guard->property("backlogItemId").toString(),
                                  QStringLiteral("The agent stopped without a final report (%1).").arg(guard->statusText()));
            });
    });
}

void Backlogs::onAgentTurn(const QString &backlogId, const QString &itemId, Agent *agent, const QString &finalText)
{
    Backlog *b = find(backlogId);
    Item *i = b ? findItem(*b, itemId) : nullptr;
    if (!i || i->status != QLatin1String("running"))
        return;
    i->status = QStringLiteral("done");
    i->result = finalText.trimmed();
    i->updatedAt = QDateTime::currentDateTime();
    changed(*b);
    if (b->mode != QLatin1String("single"))
        QTimer::singleShot(0, agent, [agent] { agent->stop(); }); // one item per agent: free the process
    else if (b->running && hasTodo(*b)) {
        // One agent works through the items in turn: compact its context before the next one starts, once it is large.
        QTimer::singleShot(0, this, [this, backlogId, guard = QPointer<Agent>(agent)] { compactThenPump(backlogId, guard); });
        return;
    }
    QTimer::singleShot(0, this, [this, backlogId] { pump(backlogId); });
}

bool Backlogs::hasTodo(const Backlog &b)
{
    for (const Item &i : b.items)
        if (i.status == QLatin1String("todo"))
            return true;
    return false;
}

void Backlogs::compactThenPump(const QString &backlogId, Agent *agent)
{
    if (!agent || agent->contextTokens() < OrchestrationHub::autoCompactThreshold(agent)) {
        pump(backlogId);
        return;
    }
    agent->setProperty("backlogCompacting", true);
    agent->compact();
    if (!agent->isBusy()) { // nothing to wait for (compaction couldn't start)
        agent->setProperty("backlogCompacting", false);
        pump(backlogId);
        return;
    }
    // Busy until the compaction run ends; the next item then starts on the compacted context.
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(agent, &Agent::statusChanged, this, [this, backlogId, guard = QPointer<Agent>(agent), conn] {
        if (guard && guard->isBusy())
            return;
        disconnect(*conn);
        if (guard)
            guard->setProperty("backlogCompacting", false);
        pump(backlogId);
    });
}

void Backlogs::onAgentFailed(const QString &backlogId, const QString &itemId, const QString &error)
{
    Backlog *b = find(backlogId);
    Item *i = b ? findItem(*b, itemId) : nullptr;
    if (!i || i->status != QLatin1String("running"))
        return;
    i->status = QStringLiteral("failed");
    i->result = error;
    i->updatedAt = QDateTime::currentDateTime();
    changed(*b);
    QTimer::singleShot(0, this, [this, backlogId] { pump(backlogId); });
}

QObject *Backlogs::proposeItems(const QString &id, const QString &engine, const QString &model, const QString &hint)
{
    const Backlog *b = find(id);
    if (!b)
        return nullptr;
    QStringList existing;
    for (const Item &i : b->items)
        existing << QStringLiteral("- [%1] %2").arg(i.status, i.title);
    const QVariantMap e = m_app->workspace()->expert(b->expertId);
    QString prompt = QStringLiteral("Propose items for the backlog \"%1\"%2.\n")
                         .arg(b->name, b->description.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(b->description));
    if (!e.isEmpty())
        prompt += QStringLiteral("The items will be done one at a time by the expert \"%1\": %2\n")
                      .arg(e.value(QStringLiteral("name")).toString(), e.value(QStringLiteral("description")).toString());
    if (!existing.isEmpty())
        prompt += QStringLiteral("\nAlready in the backlog (don't duplicate):\n") + existing.join(QLatin1Char('\n')) + QLatin1Char('\n');
    if (!hint.trimmed().isEmpty())
        prompt += QStringLiteral("\nWhat I'm looking for: ") + hint.trimmed() + QLatin1Char('\n');
    Agent::Options o;
    o.engine = cleanEngine(engine);
    o.role = QStringLiteral("backlog-planner");
    o.name = QStringLiteral("planner · %1").arg(b->name);
    o.cwd = b->projectPath;
    o.model = model;
    o.permissionMode = EngineCatalog::isClaudeCode(o.engine) ? QStringLiteral("default") : QStringLiteral("plan");
    o.backlogId = id;
    o.task = prompt;
    Agent *a = m_app->spawn(o);
    if (a)
        m_app->setCurrentAgent(a);
    return a;
}

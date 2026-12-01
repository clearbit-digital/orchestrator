#include "Approvals.h"
#include "AppController.h"

namespace {

struct Category {
    const char *id;
    const char *label;
    const char *description;
    const char *defaultPolicy;
};

// Most agent-initiated changes ask by default. Plain bookkeeping that the user asked
// the agent to do (its own goal todos, saving its own images) is allowed by default.
const Category kCategories[] = {
    {"screen.capture", "Capture your screen", "An agent takes a screenshot of your screen (capture_screen).", "ask"},
    {"screenshot.save", "Add images to the gallery", "An agent adds an image it produced to the project's screenshots gallery.", "allow"},
    {"expert.update", "Update an expert", "An agent proposes changes to an expert's preprompt or skills (e.g. a technique it learned).", "ask"},
    {"expert.save", "Create or replace an expert", "The expert builder or help agent saves an expert.", "ask"},
    {"workflow.update", "Update a workflow", "An orchestrator proposes a refinement to the workflow it follows.", "ask"},
    {"workflow.save", "Create or replace a workflow", "The workflow builder or help agent saves a workflow.", "ask"},
    {"backlog.items", "Add backlog items", "An agent adds items to a backlog. Ask: they wait as proposed items for you to approve on the Backlogs page (the agent isn't blocked).", "ask"},
    {"backlog.create", "Create a backlog", "The help agent creates a backlog.", "ask"},
    {"project.context", "Change project context", "An agent changes a project's shared context notes.", "ask"},
    {"product.save", "Create or change a product", "The help agent saves a product / subprojects.", "ask"},
    {"models.settings", "Change model settings", "The help agent changes model tiers or favourite models.", "ask"},
    {"goal.plan", "Goal re-planning", "A goal agent replaces or extends its own todo list as it learns more.", "allow"},
    {"client-spawn", "Agents started from a box", "A program in a basebox box (heoagent) starts an agent in a project outside its box.", "ask"},
};

const Category *findCategory(const QString &id)
{
    for (const auto &c : kCategories)
        if (id == QLatin1String(c.id))
            return &c;
    return nullptr;
}

} // namespace

Approvals::Approvals(AppController *app)
    : QObject(app)
    , m_app(app)
{
}

QVariantList Approvals::policies() const
{
    QVariantList out;
    for (const auto &c : kCategories)
        out << QVariantMap{{QStringLiteral("id"), QString::fromLatin1(c.id)},
                           {QStringLiteral("label"), QString::fromUtf8(c.label)},
                           {QStringLiteral("description"), QString::fromUtf8(c.description)},
                           {QStringLiteral("policy"), policy(QString::fromLatin1(c.id))},
                           {QStringLiteral("defaultPolicy"), QString::fromLatin1(c.defaultPolicy)}};
    return out;
}

QString Approvals::policy(const QString &category) const
{
    const Category *c = findCategory(category);
    const QString def = c ? QString::fromLatin1(c->defaultPolicy) : QStringLiteral("ask");
    const QString p = m_app->setting(QStringLiteral("approvals/%1").arg(category), def).toString();
    return (p == QLatin1String("allow") || p == QLatin1String("deny")) ? p : QStringLiteral("ask");
}

void Approvals::setPolicy(const QString &category, const QString &p)
{
    if (p != QLatin1String("ask") && p != QLatin1String("allow") && p != QLatin1String("deny"))
        return;
    m_app->setSetting(QStringLiteral("approvals/%1").arg(category), p);
    emit policiesChanged();
}

void Approvals::resetPolicies()
{
    for (const auto &c : kCategories)
        m_app->setSetting(QStringLiteral("approvals/%1").arg(QString::fromLatin1(c.id)), QString::fromLatin1(c.defaultPolicy));
    emit policiesChanged();
}

// Changes that reach past an agent's own basebox box: the host (its screen) or what other boxes' agents get (experts,
// workflows, other projects' context and backlogs, products, model settings).
static bool reachesBeyondBox(const QString &category)
{
    static const QStringList beyond{QStringLiteral("screen.capture"), QStringLiteral("expert.update"), QStringLiteral("expert.save"),
                                    QStringLiteral("workflow.update"), QStringLiteral("workflow.save"), QStringLiteral("backlog.items"),
                                    QStringLiteral("backlog.create"), QStringLiteral("project.context"), QStringLiteral("product.save"),
                                    QStringLiteral("models.settings")};
    return beyond.contains(category);
}

// Decided by the policy alone: an agent's bypass mode (a box's "Work without asking") never answers them for you.
static bool neverByBypass(const QString &category)
{
    return category == QLatin1String("client-spawn");
}

QString Approvals::request(Agent *agent, const QString &category, const QString &title, const QString &summary,
                           const QVariantMap &detail, Done done)
{
    const QString pol = policy(category);
    // An agent in a basebox box decides nothing beyond it (Boxes.h): those changes ask you every time, whatever the policy
    // or its bypass mode (an explicit "deny" still stands).
    const bool beyondBox = agent && !agent->box().isEmpty() && reachesBeyondBox(category);
    if (pol == QLatin1String("allow") && !beyondBox) {
        done(true, {});
        return {};
    }
    if (agent && agent->fullAutonomy() && !beyondBox && !neverByBypass(category)) {
        // Bypass means no prompts: the "ask" policy gives way (an explicit "deny" in Settings > Approvals still stands).
        if (pol != QLatin1String("deny")) {
            done(true, {});
            return {};
        }
    }
    if (pol == QLatin1String("deny") || !agent) {
        done(false, QStringLiteral("Not allowed: the user's settings block \"%1\".").arg(findCategory(category) ? QString::fromUtf8(findCategory(category)->label) : category));
        return {};
    }
    const QString id = QStringLiteral("app-%1").arg(++m_seq);
    TranscriptItem it;
    it.kind = QStringLiteral("permission");
    it.requestId = id;
    it.permissionState = QStringLiteral("pending");
    it.toolName = category;
    it.toolKind = QStringLiteral("approval");
    it.toolSummary = beyondBox ? QStringLiteral("%1 (asked from box %2)").arg(title, agent->box()) : title; // where the request comes from
    it.text = summary;
    it.toolDetail = detail;
    it.toolDetail[QStringLiteral("category")] = category;
    it.toolDetail[QStringLiteral("categoryLabel")] = findCategory(category) ? QString::fromUtf8(findCategory(category)->label) : category;
    it.meta[QStringLiteral("canAlways")] = !beyondBox; // "Don't ask again" would let every box decide it
    const QString itemId = agent->transcript()->append(it);
    m_pending.insert(id, {agent->id(), category, itemId, std::move(done)});
    agent->setPendingPermissions(agent->pendingPermissionList().size());
    agent->bumpUnread();
    emit pendingChanged();
    emit m_app->notify(QStringLiteral("%1 asks: %2").arg(agent->name(), title), summary.left(160), agent->id(), QStringLiteral("attention"));
    emit agent->permissionRequested(id);
    return id;
}

void Approvals::markItem(const Pending &p, const QString &state, const QString &note)
{
    Agent *a = m_app->agentById(p.agentId);
    if (!a)
        return;
    a->transcript()->update(p.itemId, [&](TranscriptItem &t) {
        t.permissionState = state;
        if (!note.isEmpty())
            t.meta[QStringLiteral("note")] = note;
    });
    a->setPendingPermissions(a->pendingPermissionList().size());
}

bool Approvals::resolve(const QString &requestId, const QString &decision, const QString &message)
{
    if (!m_pending.contains(requestId))
        return false;
    const Pending p = m_pending.take(requestId);
    const bool allow = decision != QLatin1String("deny");
    if (decision == QLatin1String("allowAlways"))
        setPolicy(p.category, QStringLiteral("allow"));
    markItem(p, allow ? QStringLiteral("allowed") : QStringLiteral("denied"), message);
    emit pendingChanged();
    p.done(allow, allow ? QString() : (message.isEmpty() ? QStringLiteral("The user declined.") : QStringLiteral("The user declined: %1").arg(message)));
    return true;
}

void Approvals::cancel(const QString &requestId, const QString &reason)
{
    if (!m_pending.contains(requestId))
        return;
    const Pending p = m_pending.take(requestId);
    markItem(p, QStringLiteral("denied"), reason);
    emit pendingChanged();
}

void Approvals::cancelForAgent(const QString &agentId, const QString &reason)
{
    QStringList ids;
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
        if (it.value().agentId == agentId)
            ids << it.key();
    for (const QString &id : ids) {
        const Pending p = m_pending.value(id);
        cancel(id, reason);
        p.done(false, reason);
    }
}

void Approvals::approveForAgent(const QString &agentId)
{
    const Agent *a = m_app->agentById(agentId);
    const bool boxed = a && !a->box().isEmpty();
    QStringList ids;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        if (it->agentId == agentId && policy(it->category) != QLatin1String("deny") && !(boxed && reachesBeyondBox(it->category))
            && !neverByBypass(it->category))
            ids << it.key();
    for (const QString &id : std::as_const(ids))
        resolve(id, QStringLiteral("allow"), {});
}

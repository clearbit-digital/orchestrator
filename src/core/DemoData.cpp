// Sample agents & transcripts for UI development and screenshots (`--demo`).
#include "AppController.h"

#include <QDir>
#include <QJsonObject>
#include <QLocale>

namespace {

TranscriptItem item(const QString &kind, const QString &text = {})
{
    TranscriptItem t;
    t.kind = kind;
    t.text = text;
    return t;
}

TranscriptItem tool(const QString &name, const QString &kind, const QString &summary, const QVariantMap &detail,
                    const QString &output, const QString &status = QStringLiteral("done"))
{
    TranscriptItem t;
    t.kind = QStringLiteral("tool");
    t.toolName = name;
    t.toolKind = kind;
    t.toolSummary = summary;
    t.toolDetail = detail;
    QStringList lines;
    for (auto it = detail.begin(); it != detail.end(); ++it)
        lines << QStringLiteral("  \"%1\": \"%2\"").arg(it.key(), it.value().toString().left(80));
    t.toolInput = QStringLiteral("{\n") + lines.join(QStringLiteral(",\n")) + QStringLiteral("\n}");
    t.toolOutput = output;
    t.toolStatus = status;
    return t;
}

TranscriptItem bus(const QString &from, const QString &to, const QString &dir, const QString &text, const QString &msgKind = QStringLiteral("message"))
{
    TranscriptItem t;
    t.kind = QStringLiteral("bus");
    t.fromName = from;
    t.toName = to;
    t.direction = dir;
    t.text = text;
    t.meta[QStringLiteral("msgKind")] = msgKind;
    return t;
}

TranscriptItem result(int ms, double cost, qint64 in, qint64 out)
{
    TranscriptItem t;
    t.kind = QStringLiteral("result");
    t.meta[QStringLiteral("durationMs")] = ms;
    t.meta[QStringLiteral("costUsd")] = cost;
    t.meta[QStringLiteral("inputTokens")] = in;
    t.meta[QStringLiteral("outputTokens")] = out;
    return t;
}

} // namespace

void AppController::loadDemoData()
{
    m_persist = false; // never write sample agents into the saved roster
    const QString proj = QDir::homePath() + QStringLiteral("/projects/acme-web");

    auto mk = [this](const QString &engine, const QString &role, const QString &name, const QString &cwd,
                     const QString &model, const QString &parent, const QString &task) {
        Agent::Options o;
        o.engine = engine;
        o.role = role;
        o.name = name;
        o.cwd = cwd;
        o.model = model;
        o.parentId = parent;
        o.task = task;
        o.permissionMode = defaultPermissionMode(engine, role);
        auto *a = new Agent(nextAgentId(engine), o, this);
        wireAgent(a);
        return a;
    };

    // ---- Orchestrator --------------------------------------------------------
    Agent *orch = mk(QStringLiteral("claude"), QStringLiteral("orchestrator"), QStringLiteral("orchestrator"), proj,
                     QStringLiteral("opus"), {}, QStringLiteral("Migrate the auth flow to OAuth and add tests"));
    orch->setSessionId(QStringLiteral("5f0c1e2a-9a3b-4f7e-8d21-3c4b5a6d7e8f"));
    auto *t = orch->transcript();
    t->append(item(QStringLiteral("system"), QStringLiteral("Session started · Claude Code 2.1.288 · opus · ~/projects/acme-web")));
    t->append(item(QStringLiteral("user"), QStringLiteral("Migrate the login flow from session cookies to OAuth (GitHub + Google). Split the work: one agent on the backend, one on the frontend, and have them coordinate on the token contract. Add tests.")));
    t->append(item(QStringLiteral("thinking"), QStringLiteral("Two independent surfaces — `server/auth` and `web/src/auth`. The shared contract is the `/api/session` response shape; I'll pin that first so both workers build against the same thing.")));
    t->append(item(QStringLiteral("assistant"), QStringLiteral("I'll pin down the token contract first, then split the work.\n\n**Plan**\n1. Define `SessionToken` in `shared/auth.ts`\n2. `backend` → OAuth callback routes + refresh rotation (Claude Code)\n3. `frontend` → login screen, PKCE redirect, token storage (Command Code)\n4. I'll review both and run the e2e suite.")));
    t->append(tool(QStringLiteral("Read"), QStringLiteral("read"), QStringLiteral("server/auth/session.ts"),
                   {{QStringLiteral("file_path"), proj + QStringLiteral("/server/auth/session.ts")}},
                   QStringLiteral("export async function createSession(user: User) {\n  const sid = randomBytes(32).toString('hex');\n  await redis.set(`sess:${sid}`, user.id, 'EX', 86400);\n  return sid;\n}")));
    t->append(tool(QStringLiteral("Write"), QStringLiteral("write"), QStringLiteral("shared/auth.ts"),
                   {{QStringLiteral("file_path"), proj + QStringLiteral("/shared/auth.ts")},
                    {QStringLiteral("content"), QStringLiteral("export interface SessionToken {\n  accessToken: string;\n  refreshToken: string;\n  expiresAt: number;\n  provider: 'github' | 'google';\n}\n")}},
                   QStringLiteral("File created successfully")));
    t->append(tool(QStringLiteral("spawn_agent"), QStringLiteral("orchestrate"), QStringLiteral("backend · Claude Code · OAuth callback routes"),
                   {{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("backend")},
                    {QStringLiteral("task"), QStringLiteral("Implement /auth/:provider/callback and refresh-token rotation against shared/auth.ts")}},
                   QStringLiteral("Spawned agent a2 (backend)")));
    t->append(tool(QStringLiteral("spawn_agent"), QStringLiteral("orchestrate"), QStringLiteral("frontend · Command Code · login screen + PKCE"),
                   {{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("name"), QStringLiteral("frontend")},
                    {QStringLiteral("task"), QStringLiteral("Build the OAuth login screen with PKCE redirect; store SessionToken")}},
                   QStringLiteral("Spawned agent a3 (frontend)")));
    t->append(bus(QStringLiteral("backend"), QStringLiteral("orchestrator"), QStringLiteral("in"),
                  QStringLiteral("Should refresh tokens be rotated on every use, or only when < 5 min from expiry?"), QStringLiteral("question")));
    t->append(bus(QStringLiteral("orchestrator"), QStringLiteral("backend"), QStringLiteral("out"),
                  QStringLiteral("Rotate on every use and revoke the old one — reuse detection matters more than the extra write."), QStringLiteral("reply")));
    t->append(bus(QStringLiteral("frontend"), QStringLiteral("orchestrator"), QStringLiteral("in"),
                  QStringLiteral("Login screen done. Using `expiresAt` to schedule silent refresh 60s early. Waiting on the callback URL format.")));
    {
        TranscriptItem w = tool(QStringLiteral("wait_for_agents"), QStringLiteral("orchestrate"), QStringLiteral("backend, frontend"),
                                {{QStringLiteral("agent_ids"), QStringLiteral("a2, a3")}}, {}, QStringLiteral("running"));
        t->append(w);
    }
    orch->setTitle(QStringLiteral("OAuth Migration with Tests"));
    orch->setStatus(QStringLiteral("busy"), QStringLiteral("Waiting for agents"));
    orch->setSummary(QStringLiteral("Coordinating backend + frontend on the OAuth migration; contract pinned in shared/auth.ts"));
    orch->addUsage(1.84, 412000, 9800, 61000, 3);

    // ---- Worker: backend (Claude Code) ---------------------------------------
    Agent *be = mk(QStringLiteral("claude"), QStringLiteral("worker"), QStringLiteral("backend"), proj,
                   QStringLiteral("sonnet"), orch->id(), QStringLiteral("Implement OAuth callback routes and refresh-token rotation"));
    t = be->transcript();
    t->append(bus(QStringLiteral("orchestrator"), QStringLiteral("backend"), QStringLiteral("in"),
                  QStringLiteral("Implement /auth/:provider/callback and refresh-token rotation against shared/auth.ts"), QStringLiteral("task")));
    t->append(item(QStringLiteral("assistant"), QStringLiteral("Starting with the callback handler. I'll reuse the existing `redis` client for refresh-token storage.")));
    t->append(tool(QStringLiteral("Bash"), QStringLiteral("bash"), QStringLiteral("rg -n \"createSession\" server/"),
                   {{QStringLiteral("command"), QStringLiteral("rg -n \"createSession\" server/")}},
                   QStringLiteral("server/auth/session.ts:3:export async function createSession(user: User) {\nserver/routes/login.ts:18:  const sid = await createSession(user);\nserver/routes/signup.ts:41:  const sid = await createSession(user);")));
    t->append(tool(QStringLiteral("Edit"), QStringLiteral("edit"), QStringLiteral("server/routes/login.ts"),
                   {{QStringLiteral("file_path"), proj + QStringLiteral("/server/routes/login.ts")},
                    {QStringLiteral("old_string"), QStringLiteral("  const sid = await createSession(user);\n  res.cookie('sid', sid, { httpOnly: true });")},
                    {QStringLiteral("new_string"), QStringLiteral("  const token = await issueToken(user, provider);\n  res.json(token satisfies SessionToken);")}},
                   QStringLiteral("The file has been updated.")));
    t->append(bus(QStringLiteral("backend"), QStringLiteral("orchestrator"), QStringLiteral("out"),
                  QStringLiteral("Should refresh tokens be rotated on every use, or only when < 5 min from expiry?"), QStringLiteral("question")));
    t->append(bus(QStringLiteral("orchestrator"), QStringLiteral("backend"), QStringLiteral("in"),
                  QStringLiteral("Rotate on every use and revoke the old one — reuse detection matters more than the extra write."), QStringLiteral("reply")));
    {
        TranscriptItem p;
        p.kind = QStringLiteral("permission");
        p.requestId = QStringLiteral("perm-1");
        p.permissionState = QStringLiteral("pending");
        p.toolName = QStringLiteral("Bash");
        p.toolKind = QStringLiteral("bash");
        p.toolSummary = QStringLiteral("npm run test -- server/auth");
        p.toolDetail = {{QStringLiteral("command"), QStringLiteral("npm run test -- server/auth")},
                        {QStringLiteral("description"), QStringLiteral("Run the auth test suite")}};
        t->append(p);
    }
    be->setTitle(QStringLiteral("OAuth Callback and Token Rotation"));
    be->setStatus(QStringLiteral("waiting"), QStringLiteral("Waiting for permission · Bash"));
    be->setPendingPermissions(1);
    be->setSummary(QStringLiteral("Callback route done; rotating refresh tokens on every use. Wants to run the auth tests."));
    be->addUsage(0.62, 188000, 4200, 34000, 2);
    be->bumpUnread();

    // ---- Worker: frontend (Command Code) -------------------------------------
    Agent *fe = mk(QStringLiteral("cmd"), QStringLiteral("worker"), QStringLiteral("frontend"), proj,
                   QStringLiteral("deepseek/deepseek-v4-pro"), orch->id(), QStringLiteral("Build the OAuth login screen with PKCE"));
    t = fe->transcript();
    t->append(bus(QStringLiteral("orchestrator"), QStringLiteral("frontend"), QStringLiteral("in"),
                  QStringLiteral("Build the OAuth login screen with PKCE redirect; store SessionToken"), QStringLiteral("task")));
    t->append(tool(QStringLiteral("read_file"), QStringLiteral("read"), QStringLiteral("web/src/auth/Login.tsx"),
                   {{QStringLiteral("file_path"), proj + QStringLiteral("/web/src/auth/Login.tsx")}}, QStringLiteral("Read 1/1 file, 84 lines")));
    t->append(tool(QStringLiteral("edit_file"), QStringLiteral("edit"), QStringLiteral("web/src/auth/Login.tsx"),
                   {{QStringLiteral("file_path"), proj + QStringLiteral("/web/src/auth/Login.tsx")},
                    {QStringLiteral("old_string"), QStringLiteral("<form onSubmit={submitPassword}>")},
                    {QStringLiteral("new_string"), QStringLiteral("<ProviderButtons onSelect={startPkce} />")}},
                   QStringLiteral("Edited 1 file")));
    t->append(bus(QStringLiteral("frontend"), QStringLiteral("orchestrator"), QStringLiteral("out"),
                  QStringLiteral("Login screen done. Using `expiresAt` to schedule silent refresh 60s early. Waiting on the callback URL format.")));
    {
        TranscriptItem a = item(QStringLiteral("assistant"), QStringLiteral("Now wiring the silent-refresh timer into `useSession()`"));
        a.streaming = true;
        t->append(a);
    }
    fe->setTitle(QStringLiteral("PKCE Login Screen"));
    fe->setStatus(QStringLiteral("busy"), QStringLiteral("Writing web/src/auth/useSession.ts"));
    fe->setSummary(QStringLiteral("Login screen with GitHub/Google buttons done; wiring silent refresh"));
    fe->addUsage(0.09, 240000, 6100, 41000, 4);

    // ---- Queued behind the orchestrator: starts in a fresh session when its turn ends ----
    Agent *next = mk(QStringLiteral("claude"), QStringLiteral("standalone"), QStringLiteral("e2e-tests"), proj, QStringLiteral("sonnet"), {},
                     QStringLiteral("Once the OAuth migration is in: add Playwright e2e tests for GitHub and Google login, silent refresh "
                                    "and logout, and run them in CI."));
    armQueue(next, orch->id());

    // ---- Standalone Command Code session --------------------------------------
    Agent *solo = mk(QStringLiteral("cmd"), QStringLiteral("standalone"), QStringLiteral("docs-site"),
                     QDir::homePath() + QStringLiteral("/projects/docs"), QStringLiteral("moonshotai/kimi-k3"), {}, {});
    t = solo->transcript();
    t->append(item(QStringLiteral("user"), QStringLiteral("Fix the broken anchors in the API reference sidebar.")));
    t->append(tool(QStringLiteral("shell_command"), QStringLiteral("bash"), QStringLiteral("npm run lint:links"),
                   {{QStringLiteral("command"), QStringLiteral("npm run lint:links")}},
                   QStringLiteral("✖ 3 broken anchors\n  api/clients.md#retries\n  api/clients.md#timeouts\n  guides/auth.md#oauth"),
                   QStringLiteral("error")));
    t->append(item(QStringLiteral("assistant"), QStringLiteral("Fixed all three anchors — the headings were renamed in `a41c2e` but the sidebar wasn't regenerated. `npm run lint:links` now passes.")));
    t->append(result(48200, 0.03, 61000, 1900));
    solo->setTitle(QStringLiteral("Fix API Reference Anchors"));
    solo->setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    solo->setSummary(QStringLiteral("Fixed all three anchors; link lint passes"));
    solo->addUsage(0.03, 61000, 1900, 22000, 1);

    // ---- Comms feed ---------------------------------------------------------
    auto msg = [this](Agent *from, Agent *to, const QString &text, const QString &kind, const QString &state) {
        CommsMessage m;
        m.fromId = from->id();
        m.fromName = from->name();
        m.toId = to->id();
        m.toName = to->name();
        m.text = text;
        m.kind = kind;
        m.state = state;
        return m_comms->append(m);
    };
    msg(orch, be, QStringLiteral("Implement /auth/:provider/callback and refresh-token rotation against shared/auth.ts"), QStringLiteral("message"), QStringLiteral("delivered"));
    msg(orch, fe, QStringLiteral("Build the OAuth login screen with PKCE redirect; store SessionToken"), QStringLiteral("message"), QStringLiteral("delivered"));
    const QString q = msg(be, orch, QStringLiteral("Should refresh tokens be rotated on every use, or only when < 5 min from expiry?"), QStringLiteral("question"), QStringLiteral("answered"));
    {
        CommsMessage r;
        r.fromId = orch->id();
        r.fromName = orch->name();
        r.toId = be->id();
        r.toName = be->name();
        r.text = QStringLiteral("Rotate on every use and revoke the old one — reuse detection matters more than the extra write.");
        r.kind = QStringLiteral("reply");
        r.replyTo = q;
        r.state = QStringLiteral("delivered");
        m_comms->append(r);
    }
    msg(fe, orch, QStringLiteral("Login screen done. Using `expiresAt` to schedule silent refresh 60s early. Waiting on the callback URL format."), QStringLiteral("message"), QStringLiteral("delivered"));
    msg(fe, be, QStringLiteral("What's the exact callback path — /auth/github/callback or /api/auth/callback?provider=github?"), QStringLiteral("question"), QStringLiteral("pending"));

    // ---- Standalone Claude Code agent with question + plan cards --------------
    Agent *planner = mk(QStringLiteral("claude"), QStringLiteral("standalone"), QStringLiteral("billing"),
                        QDir::homePath() + QStringLiteral("/projects/acme-web"), QStringLiteral("sonnet"), {},
                        QStringLiteral("Plan the move from Stripe Checkout to Stripe Elements"));
    t = planner->transcript();
    t->append(item(QStringLiteral("user"), QStringLiteral("Plan the move from Stripe Checkout to Stripe Elements. Don't change code yet.")));
    {
        TranscriptItem q;
        q.kind = QStringLiteral("permission");
        q.requestId = QStringLiteral("perm-q1");
        q.permissionState = QStringLiteral("allowed");
        q.toolName = QStringLiteral("AskUserQuestion");
        q.toolKind = QStringLiteral("other");
        q.toolSummary = QStringLiteral("Which payment methods must Elements support at launch?");
        q.toolDetail = {{QStringLiteral("questions"), QVariantList{QVariantMap{
                             {QStringLiteral("question"), QStringLiteral("Which payment methods must Elements support at launch?")},
                             {QStringLiteral("header"), QStringLiteral("Payment methods")},
                             {QStringLiteral("multiSelect"), true},
                             {QStringLiteral("options"), QVariantList{
                                  QVariantMap{{QStringLiteral("label"), QStringLiteral("Cards")}, {QStringLiteral("description"), QStringLiteral("Visa, Mastercard, Amex")}},
                                  QVariantMap{{QStringLiteral("label"), QStringLiteral("Apple Pay / Google Pay")}, {QStringLiteral("description"), QStringLiteral("Wallets via the Payment Request button")}},
                                  QVariantMap{{QStringLiteral("label"), QStringLiteral("SEPA debit")}, {QStringLiteral("description"), QStringLiteral("EU bank transfers")}}}}}}}};
        q.meta[QStringLiteral("answers")] = QVariantMap{{QStringLiteral("Which payment methods must Elements support at launch?"), QStringLiteral("Cards, Apple Pay / Google Pay")}};
        t->append(q);
    }
    t->append(tool(QStringLiteral("Grep"), QStringLiteral("search"), QStringLiteral("stripe.redirectToCheckout  in web/src"),
                   {{QStringLiteral("pattern"), QStringLiteral("stripe.redirectToCheckout")}, {QStringLiteral("path"), QStringLiteral("web/src")}},
                   QStringLiteral("web/src/billing/Upgrade.tsx:42\nweb/src/billing/Renew.tsx:17")));
    {
        TranscriptItem p;
        p.kind = QStringLiteral("permission");
        p.requestId = QStringLiteral("perm-plan");
        p.permissionState = QStringLiteral("pending");
        p.toolName = QStringLiteral("ExitPlanMode");
        p.toolKind = QStringLiteral("other");
        p.toolSummary = QStringLiteral("Plan: Stripe Elements migration");
        p.toolDetail = {{QStringLiteral("plan"), QStringLiteral(
                             "## Stripe Elements migration\n\n"
                             "1. **Server** — add `POST /api/billing/intent` creating a PaymentIntent (cards + wallets).\n"
                             "2. **Client** — replace `redirectToCheckout` in `Upgrade.tsx` and `Renew.tsx` with `<PaymentElement>`.\n"
                             "3. **Webhooks** — handle `payment_intent.succeeded` instead of `checkout.session.completed`.\n"
                             "4. **Tests** — Stripe test clocks for renewals; e2e with test cards.\n\n"
                             "Risk: renewals created before the switch still arrive as Checkout sessions — keep both handlers for 30 days.")}};
        t->append(p);
    }
    planner->setTitle(QStringLiteral("Stripe Elements Migration Plan"));
    planner->setStatus(QStringLiteral("waiting"), QStringLiteral("Waiting for plan approval"));
    planner->setPendingPermissions(1);
    planner->setSummary(QStringLiteral("Plan ready: PaymentIntent endpoint, PaymentElement in Upgrade/Renew, webhook switch with 30-day overlap"));
    planner->addUsage(0.41, 96000, 3100, 28000, 1);
    planner->setContextWindow(200000);
    planner->setSlashCommands({QVariantMap{{QStringLiteral("name"), QStringLiteral("compact")}, {QStringLiteral("description"), QStringLiteral("Clear conversation history but keep a summary in context")}},
                               QVariantMap{{QStringLiteral("name"), QStringLiteral("context")}, {QStringLiteral("description"), QStringLiteral("Show current context usage")}},
                               QVariantMap{{QStringLiteral("name"), QStringLiteral("review")}, {QStringLiteral("description"), QStringLiteral("Review a pull request")}, {QStringLiteral("argumentHint"), QStringLiteral("[pr]")}},
                               QVariantMap{{QStringLiteral("name"), QStringLiteral("security-review")}, {QStringLiteral("description"), QStringLiteral("Security review of pending changes")}}});
    orch->setSlashCommands(planner->slashCommands());
    be->setSlashCommands(planner->slashCommands());
    orch->setContextWindow(200000);
    be->setContextWindow(200000);

    // ---- Restored agent holding side-channel messages -------------------------
    Agent *legacy = mk(QStringLiteral("claude"), QStringLiteral("standalone"), QStringLiteral("legacy-api"),
                       QDir::homePath() + QStringLiteral("/projects/legacy-api"), QStringLiteral("opus"), {}, {});
    legacy->transcript()->append(item(QStringLiteral("user"), QStringLiteral("Remove the deprecated /v1/users endpoints.")));
    legacy->transcript()->append(item(QStringLiteral("assistant"), QStringLiteral("Removed `/v1/users` and `/v1/users/:id`; the v2 routes cover both. Tests pass.")));
    legacy->setTitle(QStringLiteral("Remove Deprecated v1 Endpoints"));
    legacy->setStatus(QStringLiteral("stopped"), QStringLiteral("Restored — resume to continue"));
    legacy->setQueuedCount(2);
    legacy->setSummary(QStringLiteral("Removed /v1/users endpoints; tests pass"));
    // "From last time" banner: legacy-api was restored from the previous run.
    m_lastSession << QVariantMap{{QStringLiteral("id"), legacy->id()}, {QStringLiteral("working"), true}};
    m_lastClosedAt = QDateTime::currentDateTime().addSecs(-2 * 3600);
    emit lastSessionChanged();

    // ---- Help agent ("Ask Orchestrator") -------------------------------------------
    Agent *help = mk(QStringLiteral("claude"), QStringLiteral("helper"), QStringLiteral("Ask Orchestrator"), QDir::homePath(), QStringLiteral("sonnet"), {}, {});
    help->transcript()->append(item(QStringLiteral("user"), QStringLiteral("How do I get a 3D-model expert working through a list of props?")));
    help->transcript()->append(tool(QStringLiteral("list_experts"), QStringLiteral("orchestrate"), QString(), {}, QStringLiteral("No experts yet.")));
    help->transcript()->append(item(QStringLiteral("assistant"), QStringLiteral(
        "Two pieces: an **expert** (how to build a model) and a **backlog** (which models to build).\n\n"
        "1. **Experts → Build with AI** — describe it (\"Blender low-poly prop modeller exporting .glb into assets/models\"). The expert builder looks at your "
        "project and writes the preprompt + a modelling skill.\n2. **Backlogs → New backlog** in your game project, pick that expert, add the props (or "
        "**Propose items with AI**).\n3. Press **Start** — each prop gets its own agent; results and reports show per item.\n\nWant me to set both up now?")));
    help->setTitle(QStringLiteral("Model-Building Backlog Setup"));
    help->setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));

    // ---- An approval card: an expert agent proposes improving its expert -------------
    {
        Agent *texturer = mk(QStringLiteral("cmd"), QStringLiteral("standalone"), QStringLiteral("Texture Enhancer · brick wall"), proj,
                             QStringLiteral("deepseek/deepseek-v4-pro"), {}, QStringLiteral("Upscale the brick wall textures"));
        texturer->transcript()->append(item(QStringLiteral("assistant"), QStringLiteral("Upscaled `brick_wall_albedo.png` 2× and regenerated the normal map; seams fixed with a 16 px offset blend.")));
        texturer->setTitle(QStringLiteral("Brick Wall Texture Upscale"));
        texturer->setStatus(QStringLiteral("waiting"), QStringLiteral("Waiting for approval · Update expert"));
        m_approvals->request(texturer, QStringLiteral("expert.update"), QStringLiteral("Update expert \"Texture Enhancer\""),
                             QStringLiteral("Tileable textures need the seam offset step — without it every upscale showed visible seams."),
                             {{QStringLiteral("expert"), QStringLiteral("Texture Enhancer")},
                              {QStringLiteral("before"), QStringLiteral("You upscale and clean up game textures.\n\n1. Upscale with Real-ESRGAN (x2).\n2. Regenerate normal/roughness maps.\n3. Save next to the original with an _hd suffix.")},
                              {QStringLiteral("after"), QStringLiteral("You upscale and clean up game textures.\n\n1. Upscale with Real-ESRGAN (x2).\n2. For tileable textures, offset by 50% and blend the seams (16 px) before and after upscaling.\n3. Regenerate normal/roughness maps.\n4. Save next to the original with an _hd suffix.")},
                              {QStringLiteral("skills"), QStringList{QStringLiteral("seamless-tiling")}}},
                             [](bool, const QString &) {});
    }

    // ---- A goal in progress ---------------------------------------------------------
    {
        Agent *g = mk(QStringLiteral("claude"), QStringLiteral("goal"), QStringLiteral("goal"), proj, QStringLiteral("opus"), {},
                      QStringLiteral("Make the map layout more realistic"));
        g->transcript()->append(item(QStringLiteral("system"), QStringLiteral("Goal: continuing (turn 6/30) · 3/7 done · next: Vary block sizes by district")));
        g->setTitle(QStringLiteral("Realistic Map Layout"));
        g->setStatus(QStringLiteral("busy"), QStringLiteral("Edit src/map/Districts.cpp"));
        m_goals->addDemoGoal(QStringLiteral("Make the map layout more realistic"), g,
                             {QVariantMap{{QStringLiteral("text"), QStringLiteral("Survey the current generator and its parameters")}, {QStringLiteral("status"), QStringLiteral("done")}, {QStringLiteral("note"), QStringLiteral("grid-based, uniform 80 m blocks")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Add a curved arterial road network")}, {QStringLiteral("status"), QStringLiteral("done")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Introduce districts (downtown, residential, industrial)")}, {QStringLiteral("status"), QStringLiteral("done")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Vary block sizes by district")}, {QStringLiteral("status"), QStringLiteral("in_progress")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Place parks and plazas")}, {QStringLiteral("status"), QStringLiteral("pending")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Keep the spawn point reachable")}, {QStringLiteral("status"), QStringLiteral("pending")}, {QStringLiteral("byUser"), true}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Screenshot before/after and compare")}, {QStringLiteral("status"), QStringLiteral("pending")}}},
                             5, 30);
    }

    // ---- A parallel-blocks goal: the lead plans, fresh workers do the todos ------------
    {
        Agent *lead = mk(QStringLiteral("claude"), QStringLiteral("goal"), QStringLiteral("search-lead"), proj, QStringLiteral("opus"), {},
                         QStringLiteral("Add full-text search to the docs site"));
        lead->setTitle(QStringLiteral("Docs Full-Text Search"));
        lead->transcript()->append(item(QStringLiteral("system"), QStringLiteral("Goal: block 1 finished · 2/2 done")));
        lead->transcript()->append(item(QStringLiteral("system"), QStringLiteral("Goal: block 2 started · 3 todos, up to 3 at once")));
        lead->setStatus(QStringLiteral("idle"), QStringLiteral("Waiting for block 2"));
        auto worker = [&](const QString &name, const QString &status, const QString &statusText) {
            Agent *w = mk(QStringLiteral("cmd"), QStringLiteral("goal-worker"), name, proj, QStringLiteral("deepseek/deepseek-v4-pro"), lead->id(), {});
            w->setStatus(status, statusText);
            return w;
        };
        Agent *w1 = worker(QStringLiteral("search-lead · Search box component"), QStringLiteral("busy"), QStringLiteral("Edit web/components/SearchBox.tsx"));
        Agent *w2 = worker(QStringLiteral("search-lead · Results page"), QStringLiteral("busy"), QStringLiteral("Writing…"));
        m_goals->addDemoGoal(QStringLiteral("Add full-text search to the docs site"), lead,
                             {QVariantMap{{QStringLiteral("text"), QStringLiteral("Build the search index at docs build time")}, {QStringLiteral("status"), QStringLiteral("done")}, {QStringLiteral("block"), 1},
                                          {QStringLiteral("report"), QStringLiteral("Added scripts/build-index.ts (MiniSearch, title+headings+body); writes public/search-index.json. Verified on 214 pages, 380 KB gzipped.")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Expose /api/search with ranking + snippets")}, {QStringLiteral("status"), QStringLiteral("done")}, {QStringLiteral("block"), 1},
                                          {QStringLiteral("report"), QStringLiteral("server/routes/search.ts: GET /api/search?q=…&limit=…, returns {title, url, snippet, score}. Tests in server/routes/search.test.ts pass.")}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Search box with keyboard shortcut (/)")}, {QStringLiteral("status"), QStringLiteral("in_progress")}, {QStringLiteral("block"), 2}, {QStringLiteral("agentId"), w1->id()}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Results page with highlighted snippets")}, {QStringLiteral("status"), QStringLiteral("in_progress")}, {QStringLiteral("block"), 2}, {QStringLiteral("agentId"), w2->id()}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("Index rebuild in CI")}, {QStringLiteral("status"), QStringLiteral("pending")}, {QStringLiteral("block"), 2}},
                              QVariantMap{{QStringLiteral("text"), QStringLiteral("End-to-end test: search → result → page")}, {QStringLiteral("status"), QStringLiteral("pending")}, {QStringLiteral("block"), 3}}},
                             4, 30);
    }

    // ---- Claude subscription usage ------------------------------------------------
    m_cmdUsage->setUsage({{QStringLiteral("plan"), QStringLiteral("Pro")}, {QStringLiteral("planStatus"), QStringLiteral("active")},
                          {QStringLiteral("usedPercent"), 38}, {QStringLiteral("requestsThisMonth"), 2412}, {QStringLiteral("daysToRenew"), 9},
                          {QStringLiteral("fiveHour"), QVariantMap{{QStringLiteral("percent"), 12}, {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(2 * 3600 + 900)}}},
                          {QStringLiteral("weekly"), QVariantMap{{QStringLiteral("percent"), 27}, {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(3 * 86400)}}},
                          {QStringLiteral("updatedAt"), QDateTime::currentDateTime().addSecs(-240)}});
    m_cursorUsage->setUsage({{QStringLiteral("plan"), QStringLiteral("Pro")}, {QStringLiteral("planStatus"), QStringLiteral("active")},
                             {QStringLiteral("includedPercent"), 64}, {QStringLiteral("includedSpendCents"), 1280}, {QStringLiteral("limitCents"), 2000},
                             {QStringLiteral("autoPercent"), 22}, {QStringLiteral("apiPercent"), 41}, {QStringLiteral("totalPercent"), 28},
                             {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addDays(12)},
                             {QStringLiteral("updatedAt"), QDateTime::currentDateTime().addSecs(-300)}});
    updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("allowed")},
                                  {QStringLiteral("unifiedWindows"), QJsonObject{
                                       {QStringLiteral("five_hour"), QJsonObject{{QStringLiteral("utilization"), 0.42},
                                                                                 {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(2 * 3600 + 900).toSecsSinceEpoch()}}},
                                       {QStringLiteral("seven_day"), QJsonObject{{QStringLiteral("utilization"), 0.31},
                                                                                 {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addDays(3).toSecsSinceEpoch()}}}}}});

    if (qEnvironmentVariableIsSet("ORCH_DEMO_ACCOUNTS")) {
        // Screenshots of several Claude accounts: two more, one nearly used up, one limited.
        auto report = [this](const QString &id, const QString &status, double five, double week) {
            QJsonObject info{{QStringLiteral("status"), status},
                             {QStringLiteral("unifiedWindows"), QJsonObject{
                                  {QStringLiteral("five_hour"), QJsonObject{{QStringLiteral("utilization"), five},
                                                                            {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(3600 + 1200).toSecsSinceEpoch()}}},
                                  {QStringLiteral("seven_day"), QJsonObject{{QStringLiteral("utilization"), week},
                                                                            {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addDays(5).toSecsSinceEpoch()}}}}}};
            if (status == QLatin1String("rejected")) {
                info.insert(QStringLiteral("rateLimitType"), QStringLiteral("five_hour"));
                info.insert(QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(3600 + 1200).toSecsSinceEpoch());
            }
            updateClaudeUsage(info, id);
        };
        report(m_claudeAccounts->addDemo(QStringLiteral("Work")), QStringLiteral("allowed"), 0.86, 0.58);
        report(m_claudeAccounts->addDemo(QStringLiteral("Side project")), QStringLiteral("rejected"), 1.0, 0.22);
    }

    if (qEnvironmentVariableIsSet("ORCH_DEMO_LIMIT")) {
        // Screenshots of the 5-hour limit / lower priority UI: ORCH_DEMO_LIMIT=1 (=on: lower priority already on).
        updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("rejected")},
                                      {QStringLiteral("rateLimitType"), QStringLiteral("five_hour")},
                                      {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(2 * 3600 + 900).toSecsSinceEpoch()},
                                      {QStringLiteral("unifiedWindows"), QJsonObject{
                                           {QStringLiteral("five_hour"), QJsonObject{{QStringLiteral("utilization"), 1.0},
                                                                                     {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(2 * 3600 + 900).toSecsSinceEpoch()}}},
                                           {QStringLiteral("seven_day"), QJsonObject{{QStringLiteral("utilization"), 0.64},
                                                                                     {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addDays(3).toSecsSinceEpoch()}}}}}});
        legacy->transcript()->append(item(QStringLiteral("user"), QStringLiteral("Now drop the v1 serializers too.")));
        legacy->transcript()->append(item(QStringLiteral("assistant"), QStringLiteral("You've hit your session limit · resets ")
                                                                           + QLocale().toString(QDateTime::currentDateTime().addSecs(2 * 3600 + 900).time(), QLocale::ShortFormat)));
        legacy->setLimitBlocked(true);
        legacy->setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        if (qgetenv("ORCH_DEMO_LIMIT") == "on")
            setClaudeLowPriority(true);
    }

    // ---- Worker proposals awaiting confirmation ---------------------------
    {
        QList<SpawnQueue::Proposal> props;
        SpawnQueue::Proposal a;
        a.orchestratorId = orch->id();
        a.orchestratorName = orch->name();
        a.name = QStringLiteral("e2e-tests");
        a.engine = a.proposedEngine = QStringLiteral("claude");
        a.model = a.proposedModel = QStringLiteral("sonnet");
        a.task = QStringLiteral("Write Playwright end-to-end tests for the GitHub and Google OAuth login flows (happy path, denied consent, "
                                "expired refresh token). Use the fixtures in web/e2e/fixtures and run them headless before reporting.");
        a.cwd = proj;
        a.isolation = QStringLiteral("worktree");
        a.reason = QStringLiteral("Multi-step test design across two providers — medium tier is enough.");
        a.permissionMode = QStringLiteral("acceptEdits");
        a.effort = a.proposedEffort = QStringLiteral("medium");
        props << a;
        SpawnQueue::Proposal b = a;
        b.name = QStringLiteral("docs");
        b.engine = b.proposedEngine = QStringLiteral("cmd");
        b.model = b.proposedModel = QStringLiteral("deepseek/deepseek-v4-pro");
        b.task = QStringLiteral("Update docs/auth.md for the new OAuth flow: setup of the GitHub/Google apps, env vars, token lifetimes.");
        b.isolation.clear();
        b.reason = QStringLiteral("Well-specified writing task — OK tier.");
        b.permissionMode = QStringLiteral("accept-edits");
        b.effort = b.proposedEffort = QString();
        props << b;
        SpawnQueue::Proposal c = a;
        c.name = QStringLiteral("security-review");
        c.engine = c.proposedEngine = QStringLiteral("claude");
        c.model = c.proposedModel = QStringLiteral("opus");
        c.task = QStringLiteral("Review the token rotation and PKCE implementation for security issues (replay, CSRF on the callback, token "
                                "leakage in logs). Report findings with file:line; do not edit code.");
        c.isolation.clear();
        c.reason = QStringLiteral("Security review needs careful reasoning — great tier.");
        c.permissionMode = QStringLiteral("plan");
        c.effort = c.proposedEffort = QStringLiteral("high");
        props << c;
        m_spawnQueue->addBatch(props, [](const QList<SpawnQueue::Proposal> &) {});
    }

    // ---- Spend history: ~10 days, two projects, all four engines (Claude has USD, the rest tokens only) ----
    {
        struct Row { const char *id, *name, *role, *engine, *model; bool second; double cost; qint64 in, out; int turns; };
        static const Row rows[] = {
            {"a2", "backend", "worker", "claude", "sonnet", false, 0.62, 188000, 4200, 2},
            {"a1", "orchestrator", "orchestrator", "claude", "opus", false, 1.10, 260000, 6100, 2},
            {"a3", "frontend", "worker", "cmd", "deepseek/deepseek-v4-flash", false, 0, 340000, 9100, 3},
            {"a7", "docs-site", "standalone", "cmd", "deepseek/deepseek-v4-flash", true, 0, 120000, 3800, 2},
            {"a8", "reviewer", "standalone", "cursor", "composer-2", true, 0, 210000, 5200, 2},
            {"a9", "migrations", "standalone", "codex", "gpt-5-codex", true, 0, 150000, 4700, 1},
            {"a10", "release-notes", "standalone", "claude", "haiku", true, 0.07, 52000, 1500, 1},
        };
        const QString proj2 = QDir::homePath() + QStringLiteral("/projects/docs-site");
        const qint64 noon = UsageLedger::midnightMs(QDate::currentDate()) + 12 * 3600 * 1000;
        int n = 0;
        for (int daysAgo = 10; daysAgo >= 1; --daysAgo) {
            for (const Row &r : rows) {
                if ((daysAgo + int(&r - rows)) % 3 == 0)
                    continue; // not every agent works every day
                const double scale = 0.4 + 0.15 * ((daysAgo * 7 + n++) % 9);
                UsageLedger::Entry e;
                e.timestampMs = noon - qint64(daysAgo) * 86400000 + (n % 5) * 3600000;
                e.agentId = QString::fromLatin1(r.id);
                e.agentName = QString::fromLatin1(r.name);
                e.role = QString::fromLatin1(r.role);
                e.project = r.second ? proj2 : proj;
                e.engine = QString::fromLatin1(r.engine);
                e.model = QString::fromLatin1(r.model);
                e.costUsd = r.cost * scale;
                e.inTokens = qint64(r.in * scale);
                e.outTokens = qint64(r.out * scale);
                e.cachedTokens = e.inTokens / 2;
                e.turns = r.turns;
                m_ledger->record(e);
            }
        }
        emit dailySpendChanged();
    }

    setCurrentAgent(orch);
}

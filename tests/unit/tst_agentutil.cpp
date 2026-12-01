// AgentUtil: tool classification/summaries, transcript loaders, atomic writes, runtime dir.
#include "AgentUtil.h"
#include "Hashing.h"
#include "testenv.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QtTest>

#include <sys/stat.h>

using namespace AgentUtil;

static QString writeLines(const QString &name, const QList<QJsonObject> &lines)
{
    const QString path = TestEnv::root() + QLatin1Char('/') + name;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    for (const QJsonObject &o : lines)
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
    f.write("not json\n\n"); // junk lines are skipped
    return path;
}

class TestAgentUtil : public QObject
{
    Q_OBJECT

private slots:
    void toolKind_data()
    {
        QTest::addColumn<QString>("tool");
        QTest::addColumn<QString>("kind");
        QTest::newRow("Bash") << "Bash" << "bash";
        QTest::newRow("run_shell_command") << "run_shell_command" << "bash";
        QTest::newRow("Edit") << "Edit" << "edit";
        QTest::newRow("edit_file") << "edit_file" << "edit";
        QTest::newRow("Write") << "Write" << "write";
        QTest::newRow("Read") << "Read" << "read";
        QTest::newRow("Grep") << "Grep" << "search";
        QTest::newRow("Glob") << "Glob" << "search";
        QTest::newRow("WebFetch") << "WebFetch" << "web";
        QTest::newRow("Task") << "Task" << "task";
        QTest::newRow("TodoWrite") << "TodoWrite" << "todo";
        QTest::newRow("spawn_agent") << "spawn_agent" << "orchestrate";
        QTest::newRow("mcp orchestrator") << "mcp__orchestrator__send_message" << "orchestrate";
        QTest::newRow("goal_ tool") << "goal_add_todo" << "todo";
        QTest::newRow("other mcp") << "mcp__github__create_issue" << "mcp";
        QTest::newRow("unknown") << "Frobnicate" << "other";
    }
    void toolKind()
    {
        QFETCH(QString, tool);
        QFETCH(QString, kind);
        QCOMPARE(AgentUtil::toolKind(tool), kind);
    }

    void toolSummary()
    {
        const QString cwd = QStringLiteral("/work/proj");
        QCOMPARE(AgentUtil::toolSummary(QStringLiteral("Bash"), {{QStringLiteral("command"), QStringLiteral("ls   -la\n src")}}, cwd),
                 QStringLiteral("ls -la src"));
        QCOMPARE(AgentUtil::toolSummary(QStringLiteral("Read"), {{QStringLiteral("file_path"), QStringLiteral("/work/proj/src/main.cpp")}}, cwd),
                 QStringLiteral("src/main.cpp"));
        QCOMPARE(AgentUtil::toolSummary(QStringLiteral("Read"),
                                        {{QStringLiteral("file_path"), QStringLiteral("/work/proj/a.txt")}, {QStringLiteral("offset"), 40}}, cwd),
                 QStringLiteral("a.txt :40"));
        // Long commands are cut to 160 characters with an ellipsis.
        const QString longCmd(400, QLatin1Char('x'));
        const QString s = AgentUtil::toolSummary(QStringLiteral("Bash"), {{QStringLiteral("command"), longCmd}}, cwd);
        QCOMPARE(s.size(), 160);
        QVERIFY(s.endsWith(QChar(0x2026)));
    }

    void relPathAndTruncate()
    {
        QCOMPARE(relPath(QStringLiteral("/a/b/c.txt"), QStringLiteral("/a/b")), QStringLiteral("c.txt"));
        QCOMPARE(relPath(QStringLiteral("/a/bc/d"), QStringLiteral("/a/b")), QStringLiteral("/a/bc/d")); // not a prefix match
        QCOMPARE(relPath(QDir::homePath() + QStringLiteral("/x"), QStringLiteral("/nowhere")), QStringLiteral("~/x"));
        QCOMPARE(truncate(QStringLiteral("abcdef"), 4), QStringLiteral("abc") + QChar(0x2026));
        QCOMPARE(truncate(QStringLiteral("abc"), 4), QStringLiteral("abc"));
    }

    void contentTextFlattens()
    {
        const QJsonArray blocks{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), QStringLiteral("one")}},
                                QJsonObject{{QStringLiteral("type"), QStringLiteral("image")}},
                                QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), QStringLiteral("two")}}};
        QCOMPARE(contentText(blocks), QStringLiteral("one\n[image]\ntwo"));
        QCOMPARE(contentText(QStringLiteral("plain")), QStringLiteral("plain"));
    }

    void loadClaudeTranscript()
    {
        const auto msg = [](const QString &type, const QString &uuid, const QJsonValue &content) {
            return QJsonObject{{QStringLiteral("type"), type},
                               {QStringLiteral("uuid"), uuid},
                               {QStringLiteral("sessionId"), QStringLiteral("sess-1")},
                               {QStringLiteral("timestamp"), QStringLiteral("2026-10-04T10:00:00Z")},
                               {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), type}, {QStringLiteral("content"), content}}}};
        };
        const QString path = writeLines(QStringLiteral("claude.jsonl"), {
            msg(QStringLiteral("user"), QStringLiteral("u1"), QStringLiteral("List the files")),
            msg(QStringLiteral("assistant"), QStringLiteral("a1"),
                QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("thinking")}, {QStringLiteral("thinking"), QStringLiteral("hmm")}},
                           QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), QStringLiteral("Sure.")}},
                           QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_use")}, {QStringLiteral("id"), QStringLiteral("t1")},
                                       {QStringLiteral("name"), QStringLiteral("Bash")},
                                       {QStringLiteral("input"), QJsonObject{{QStringLiteral("command"), QStringLiteral("ls")}}}}}),
            msg(QStringLiteral("user"), QStringLiteral("u2"),
                QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_result")}, {QStringLiteral("tool_use_id"), QStringLiteral("t1")},
                                       {QStringLiteral("content"), QStringLiteral("a.txt\nb.txt")}, {QStringLiteral("is_error"), true}}}),
            msg(QStringLiteral("user"), QStringLiteral("u3"), QStringLiteral("<system-reminder>hidden</system-reminder>")),
            msg(QStringLiteral("user"), QStringLiteral("u4"), QStringLiteral("<side-channel from=\"lead\" kind=\"task\">do it</side-channel>")),
            QJsonObject{{QStringLiteral("type"), QStringLiteral("user")}, {QStringLiteral("isSidechain"), true},
                        {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("subagent")}}}},
        });
        QString sid;
        const QList<TranscriptItem> items = AgentUtil::loadClaudeTranscript(path, QStringLiteral("/work"), &sid);
        QCOMPARE(sid, QStringLiteral("sess-1"));
        QCOMPARE(items.size(), 5);
        QCOMPARE(items[0].kind, QStringLiteral("user"));
        QCOMPARE(items[0].text, QStringLiteral("List the files"));
        QCOMPARE(items[0].meta.value(QStringLiteral("entryId")).toString(), QStringLiteral("u1"));
        QCOMPARE(items[1].kind, QStringLiteral("thinking"));
        QCOMPARE(items[2].kind, QStringLiteral("assistant"));
        QCOMPARE(items[3].kind, QStringLiteral("tool"));
        QCOMPARE(items[3].toolKind, QStringLiteral("bash"));
        QCOMPARE(items[3].toolOutput, QStringLiteral("a.txt\nb.txt"));
        QCOMPARE(items[3].toolStatus, QStringLiteral("error"));
        QCOMPARE(items[4].kind, QStringLiteral("bus"));
        QCOMPARE(items[4].fromName, QStringLiteral("lead"));
        QCOMPARE(items[4].text, QStringLiteral("do it"));
    }

    void loadCmdTranscript()
    {
        const QString path = writeLines(QStringLiteral("cmd.jsonl"), {
            QJsonObject{{QStringLiteral("type"), QStringLiteral("session")}, {QStringLiteral("id"), QStringLiteral("cmd-sess")}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("message")}, {QStringLiteral("id"), QStringLiteral("m1")},
                        {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("hi")}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("message")}, {QStringLiteral("id"), QStringLiteral("m2")},
                        {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), QStringLiteral("hello")}}}},
        });
        QString sid;
        const QList<TranscriptItem> items = AgentUtil::loadCmdTranscript(path, QStringLiteral("/work"), &sid);
        QCOMPARE(sid, QStringLiteral("cmd-sess"));
        QCOMPARE(items.size(), 2);
        QCOMPARE(items[0].kind, QStringLiteral("user"));
        QCOMPARE(items[1].kind, QStringLiteral("assistant"));
        QCOMPARE(items[1].text, QStringLiteral("hello"));
    }

    void customHeadersKeepTheUsersOwn()
    {
        const QString slow = QStringLiteral("anthropic-usage-limit: slow");
        QCOMPARE(AgentUtil::withCustomHeader({}, slow), slow);
        QCOMPARE(AgentUtil::withCustomHeader(QStringLiteral("X-Proxy: 1\n"), slow), QStringLiteral("X-Proxy: 1\n") + slow);
        // the same header isn't sent twice
        QCOMPARE(AgentUtil::withCustomHeader(QStringLiteral("Anthropic-Usage-Limit: extended\nX-Proxy: 1"), slow), QStringLiteral("X-Proxy: 1\n") + slow);
    }

    void writeFileAtomic()
    {
        const QString path = TestEnv::root() + QStringLiteral("/atomic/sub/dir/file.txt");
        QVERIFY(AgentUtil::writeFileAtomic(path, "first")); // creates parent directories
        QVERIFY(AgentUtil::writeFileAtomic(path, "second"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("second"));
        f.close();

        // A failed write leaves the old contents in place and reports why.
        const QString ro = TestEnv::root() + QStringLiteral("/atomic/ro");
        QVERIFY(AgentUtil::writeFileAtomic(ro + QStringLiteral("/keep.txt"), "old"));
        QVERIFY(QFile::setPermissions(ro, QFile::ReadOwner | QFile::ExeOwner));
        if (QFileInfo(ro).isWritable())
            QSKIP("running with privileges that ignore directory permissions");
        QString err;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("could not save")));
        QVERIFY(!AgentUtil::writeFileAtomic(ro + QStringLiteral("/keep.txt"), "new", &err));
        QVERIFY(!err.isEmpty());
        QFile k(ro + QStringLiteral("/keep.txt"));
        QVERIFY(k.open(QIODevice::ReadOnly));
        QCOMPARE(k.readAll(), QByteArray("old"));
        QFile::setPermissions(ro, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    void withAttachmentsAppendsPaths()
    {
        QCOMPARE(AgentUtil::withAttachments(QStringLiteral(" look at this "), {QStringLiteral("/tmp/a.png"), QStringLiteral("/tmp/b.txt")}),
                 QStringLiteral("look at this\n[attached: /tmp/a.png]\n[attached: /tmp/b.txt]"));
        QCOMPARE(AgentUtil::withAttachments({}, {QStringLiteral("/tmp/a.png")}), QStringLiteral("[attached: /tmp/a.png]"));
        QCOMPARE(AgentUtil::withAttachments(QStringLiteral("plain"), {}), QStringLiteral("plain"));
    }

    void saveAttachmentMakesSafeUniqueFiles()
    {
        const QString dir = TestEnv::root() + QStringLiteral("/attachments");
        const QString a = AgentUtil::saveAttachment(dir, QStringLiteral("../../etc/pa ss wd.png"), "one");
        const QString b = AgentUtil::saveAttachment(dir, QStringLiteral("../../etc/pa ss wd.png"), "two");
        QVERIFY(!a.isEmpty() && !b.isEmpty() && a != b);
        QCOMPARE(QFileInfo(a).absolutePath(), QFileInfo(dir).absoluteFilePath());
        QVERIFY(QFileInfo(a).fileName().endsWith(QLatin1String("-pa_ss_wd.png")));
        QFile f(a);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("one"));
        QVERIFY(AgentUtil::saveAttachment(dir, QStringLiteral("x"), {}).isEmpty()); // nothing to store
        // Old attachments are cleaned up when a new one comes in.
        {
            QFile old(a);
            QVERIFY(old.open(QIODevice::ReadWrite));
            QVERIFY(old.setFileTime(QDateTime::currentDateTime().addDays(-30), QFileDevice::FileModificationTime));
        }
        QVERIFY(!AgentUtil::saveAttachment(dir, QStringLiteral("new.txt"), "x").isEmpty());
        QVERIFY(!QFileInfo::exists(a));
        QVERIFY(QFileInfo::exists(b));
    }

    void projectFilesForMentions()
    {
        const QString root = TestEnv::root() + QStringLiteral("/mentions");
        for (const char *f : {"README.md", "src/main.cpp", "src/ui/Composer.qml", "node_modules/x/index.js", "build/out.o", ".git/config", "build-debug/a.o", "docs/guide/composer.md"}) {
            const QString p = root + QLatin1Char('/') + QLatin1String(f);
            QVERIFY(QDir().mkpath(QFileInfo(p).path()));
            QFile file(p);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        // Everything, shallow first; generated and hidden directories skipped.
        QCOMPARE(AgentUtil::projectFiles(root, {}, 50),
                 QStringList({QStringLiteral("README.md"), QStringLiteral("src/main.cpp"), QStringLiteral("docs/guide/composer.md"), QStringLiteral("src/ui/Composer.qml")}));
        QCOMPARE(AgentUtil::projectFiles(root, {}, 2).size(), 2);
        // A name that starts with the query beats one that only contains it; the order of letters counts.
        QCOMPARE(AgentUtil::projectFiles(root, QStringLiteral("comp"), 5).size(), 2);
        QCOMPARE(AgentUtil::projectFiles(root, QStringLiteral("MAIN"), 5), QStringList({QStringLiteral("src/main.cpp")}));
        QCOMPARE(AgentUtil::projectFiles(root, QStringLiteral("smc"), 5), QStringList({QStringLiteral("src/main.cpp")}));
        QVERIFY(AgentUtil::projectFiles(root, QStringLiteral("nothing-like-this"), 5).isEmpty());
        QVERIFY(AgentUtil::projectFiles(root + QStringLiteral("/missing"), {}, 5).isEmpty());
    }

    void usageLimitError()
    {
        QVERIFY(isUsageLimitError(QStringLiteral("You've hit your session limit")));
        QVERIFY(isUsageLimitError(QStringLiteral("You've hit your usage limit")));
        QVERIFY(isUsageLimitError(QStringLiteral("rate_limit")));
        QVERIFY(isUsageLimitError(QStringLiteral("Error: quota exceeded")));
        QVERIFY(!isUsageLimitError(QStringLiteral("Unable to connect to the API")));
        QVERIFY(!isUsageLimitError(QStringLiteral("all tests pass")));
        QVERIFY(!isUsageLimitError({}));
    }

    void codexTranscript()
    {
        const QString path = writeLines(QStringLiteral("codex.jsonl"), {
            QJsonObject{{QStringLiteral("type"), QStringLiteral("session_meta")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("id"), QStringLiteral("sess-1")},
                                                               {QStringLiteral("cwd"), QStringLiteral("/tmp/proj")}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("event_msg")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("user_message")},
                                                               {QStringLiteral("message"), QStringLiteral("fix the build")}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("response_item")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("message")},
                                                               {QStringLiteral("role"), QStringLiteral("user")},
                                                               {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("input_text")},
                                                                                                                  {QStringLiteral("text"), QStringLiteral("fix the build")}}}}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("event_msg")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("agent_reasoning")},
                                                               {QStringLiteral("text"), QStringLiteral("look at the makefile")}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("event_msg")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("exec_command_end")},
                                                               {QStringLiteral("command"), QStringLiteral("make -j")},
                                                               {QStringLiteral("aggregated_output"), QStringLiteral("ok")}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("event_msg")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("view_image_tool_call")},
                                                               {QStringLiteral("path"), QStringLiteral("/tmp/proj/shot.png")}}}},
            QJsonObject{{QStringLiteral("type"), QStringLiteral("event_msg")},
                        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("agent_message")},
                                                               {QStringLiteral("message"), QStringLiteral("build is green")}}}},
        });
        const auto items = loadCodexTranscript(path, QStringLiteral("/tmp/proj"));
        QCOMPARE(items.size(), 5);
        QCOMPARE(items.at(0).kind, QStringLiteral("user"));
        QCOMPARE(items.at(0).text, QStringLiteral("fix the build"));
        QCOMPARE(items.at(1).kind, QStringLiteral("thinking"));
        QCOMPARE(items.at(2).kind, QStringLiteral("tool"));
        QCOMPARE(items.at(2).toolName, QStringLiteral("Shell"));
        QCOMPARE(items.at(2).toolStatus, QStringLiteral("done"));
        QCOMPARE(items.at(3).toolName, QStringLiteral("Read"));
        QCOMPARE(items.at(3).toolKind, QStringLiteral("read"));
        QCOMPARE(items.at(3).toolDetail.value(QStringLiteral("file_path")).toString(), QStringLiteral("/tmp/proj/shot.png"));
        QCOMPARE(items.at(4).kind, QStringLiteral("assistant"));
        QCOMPARE(items.at(4).text, QStringLiteral("build is green"));
    }

    void claudeModelNames()
    {
        QCOMPARE(claudeModelName(QStringLiteral("claude-opus-4-8")), QStringLiteral("Opus 4.8"));
        QCOMPARE(claudeModelName(QStringLiteral("claude-opus-5-5[1m]")), QStringLiteral("Opus 5.5"));
        QCOMPARE(claudeModelName(QStringLiteral("claude-fable-5-2")), QStringLiteral("Fable 5.2"));
        QCOMPARE(claudeModelName(QStringLiteral("claude-sonnet-4-20250514")), QStringLiteral("Sonnet 4"));
        QCOMPARE(claudeModelName(QStringLiteral("claude-haiku-4-5-20251001")), QStringLiteral("Haiku 4.5"));
        QCOMPARE(claudeModelName(QStringLiteral("gpt-5.4")), QStringLiteral("gpt-5.4"));
        QCOMPARE(claudeModelName(QString()), QString());
    }

    void modelFallbacks()
    {
        // As streamed (snake_case).
        ModelFallback f = parseModelFallback(QStringLiteral("model_refusal_fallback"),
                                             {{QStringLiteral("scope"), QStringLiteral("session")},
                                              {QStringLiteral("original_model"), QStringLiteral("claude-opus-5-5")},
                                              {QStringLiteral("fallback_model"), QStringLiteral("claude-opus-4-8")},
                                              {QStringLiteral("api_refusal_category"), QStringLiteral("cyber")},
                                              {QStringLiteral("content"), QStringLiteral("  Opus 4.8 is answering instead.\n")}});
        QVERIFY(f.valid());
        QCOMPARE(f.from, QStringLiteral("claude-opus-5-5"));
        QCOMPARE(f.to, QStringLiteral("claude-opus-4-8"));
        QCOMPARE(f.reason, QStringLiteral("Opus 5.5's safeguards flagged a request (cyber)"));
        QCOMPARE(f.detail, QStringLiteral("Opus 4.8 is answering instead."));
        QVERIFY(!f.local && !f.turnOnly);
        const TranscriptItem it = modelFallbackItem(f);
        QCOMPARE(it.kind, QStringLiteral("system"));
        QCOMPARE(it.text, QStringLiteral("Switched to Opus 4.8: Opus 5.5's safeguards flagged a request (cyber)"));
        QCOMPARE(it.meta.value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
        QCOMPARE(it.meta.value(QStringLiteral("detail")).toString(), f.detail);

        // A subagent's answer only; no category.
        f = parseModelFallback(QStringLiteral("model_refusal_fallback"), {{QStringLiteral("scope"), QStringLiteral("local")},
                                                                          {QStringLiteral("original_model"), QStringLiteral("claude-opus-5-5")},
                                                                          {QStringLiteral("fallback_model"), QStringLiteral("claude-opus-4-8")}});
        QVERIFY(f.local);
        QCOMPARE(modelFallbackItem(f).text, QStringLiteral("A subagent's answer came from Opus 4.8: Opus 5.5's safeguards flagged a request"));

        f = parseModelFallback(QStringLiteral("model_fallback"), {{QStringLiteral("trigger"), QStringLiteral("overloaded")},
                                                                  {QStringLiteral("original_model"), QStringLiteral("claude-opus-5-5")},
                                                                  {QStringLiteral("fallback_model"), QStringLiteral("claude-sonnet-5-5")}});
        QVERIFY(f.turnOnly && !f.local);
        QCOMPARE(modelFallbackItem(f).text, QStringLiteral("Sonnet 5.5 answers this turn: Opus 5.5 is overloaded"));

        f = parseModelFallback(QStringLiteral("model_consent_fallback"), {{QStringLiteral("original_model"), QStringLiteral("claude-fable-5-2")},
                                                                          {QStringLiteral("fallback_model"), QStringLiteral("claude-opus-5-5")}});
        QVERIFY(!f.turnOnly && !f.local);
        QCOMPARE(f.reason, QStringLiteral("Fable 5.2 needs usage credits"));

        QVERIFY(isModelFallback(QStringLiteral("model_fallback")));
        QVERIFY(!isModelFallback(QStringLiteral("model_refusal_no_fallback")));
        QVERIFY(!parseModelFallback(QStringLiteral("model_fallback"), {}).valid());
    }

    void loadClaudeTranscriptShowsModelFallbacks()
    {
        // As saved in the session's .jsonl (camelCase), the way Claude Code 2.1.32x writes it.
        const auto fallback = [](bool sidechain) {
            return QJsonObject{{QStringLiteral("type"), QStringLiteral("system")},
                               {QStringLiteral("subtype"), QStringLiteral("model_refusal_fallback")},
                               {QStringLiteral("content"), QStringLiteral("Opus 5.5's safeguards flagged this session.")},
                               {QStringLiteral("level"), QStringLiteral("warning")},
                               {QStringLiteral("scope"), QStringLiteral("session")},
                               {QStringLiteral("originalModel"), QStringLiteral("claude-opus-5-5")},
                               {QStringLiteral("fallbackModel"), QStringLiteral("claude-opus-4-8")},
                               {QStringLiteral("apiRefusalCategory"), QStringLiteral("cyber")},
                               {QStringLiteral("isSidechain"), sidechain},
                               {QStringLiteral("timestamp"), QStringLiteral("2026-11-17T10:45:55.129Z")},
                               {QStringLiteral("sessionId"), QStringLiteral("sess-2")}};
        };
        const QString path = writeLines(QStringLiteral("fallback.jsonl"),
                                        {QJsonObject{{QStringLiteral("type"), QStringLiteral("user")},
                                                     {QStringLiteral("uuid"), QStringLiteral("u1")},
                                                     {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                                                                             {QStringLiteral("content"), QStringLiteral("look at this")}}}},
                                         fallback(false), fallback(true),
                                         QJsonObject{{QStringLiteral("type"), QStringLiteral("system")}, {QStringLiteral("subtype"), QStringLiteral("informational")}}});
        const QList<TranscriptItem> items = AgentUtil::loadClaudeTranscript(path, QStringLiteral("/work"));
        QCOMPARE(items.size(), 2);
        QCOMPARE(items.at(1).kind, QStringLiteral("system"));
        QCOMPARE(items.at(1).text, QStringLiteral("Switched to Opus 4.8: Opus 5.5's safeguards flagged a request (cyber)"));
        QCOMPARE(items.at(1).meta.value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
        QVERIFY(items.at(1).timestamp.isValid());
    }

    void runtimeDirIsPrivate()
    {
        const QString run = TestEnv::root() + QStringLiteral("/rt");
        QDir().mkpath(run + QStringLiteral("/orchestrator"));
        ::chmod(QFile::encodeName(run).constData(), 0700);
        ::chmod(QFile::encodeName(run + QStringLiteral("/orchestrator")).constData(), 0755); // too open: gets fixed
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(run));
        const QString dir = AgentUtil::runtimeDir();
        QCOMPARE(dir, run + QStringLiteral("/orchestrator"));
        struct stat st {};
        QCOMPARE(::stat(QFile::encodeName(dir).constData(), &st), 0);
        QCOMPARE(int(st.st_mode & 0777), 0700);
    }

    // Project data file names, settings keys and code-map caches are named after these digests: the fast
    // macOS path must give exactly what QCryptographicHash gave before.
    void hashingMatchesQt()
    {
        QByteArray big(3 * 1024 * 1024 + 7, Qt::Uninitialized);
        for (qsizetype i = 0; i < big.size(); ++i)
            big[i] = char((i * 131) ^ (i >> 7));
        for (const QByteArray &in : {QByteArray(), QByteArray("abc"), QByteArray("/Users/someone/Projects/orchestrator"), big}) {
            QCOMPARE(hashing::sha1(in), QCryptographicHash::hash(in, QCryptographicHash::Sha1));
            QCOMPARE(hashing::sha256(in), QCryptographicHash::hash(in, QCryptographicHash::Sha256));
            QCOMPARE(hashing::hmacSha256(in, "key"), QMessageAuthenticationCode::hash(in, "key", QCryptographicHash::Sha256));
            QCOMPARE(hashing::hmacSha256("msg", in), QMessageAuthenticationCode::hash("msg", in, QCryptographicHash::Sha256));
        }
        QCOMPARE(hashing::sha1("abc").toHex(), QByteArray("a9993e364706816aba3e25717850c26c9cd0d89d"));
    }
};

QTEST_GUILESS_MAIN(TestAgentUtil)
#include "tst_agentutil.moc"

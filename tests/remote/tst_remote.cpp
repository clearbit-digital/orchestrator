// The UI's mirror of orchestrator-server (src/client, src/server, src/remote): a demo server (sample
// agents, no agent processes, no model calls) is started and checked through the same proxies the UI uses.
#include "Backend.h"
#include "RemoteClient.h"
#include "RemoteTypes.h"

#include <QFile>
#include <QJSEngine>
#include <QPointer>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

class TestRemote : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_tmp;
    QString m_socket;
    QProcess m_server;
    RemoteClient *m_client = nullptr;
    AppController *app() const { return Remote::singleton<AppController>(); }
    Agent *firstAgent(const QString &role = {}) const
    {
        for (int i = 0; i < app()->agents()->count(); ++i)
            if (Agent *a = app()->agents()->at(i); a && (role.isEmpty() || a->role() == role))
                return a;
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_tmp.isValid());
        for (const char *d : {"run", "data", "config"})
            QDir(m_tmp.path()).mkpath(QLatin1String(d));
        QFile::setPermissions(m_tmp.filePath(QStringLiteral("run")), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        qputenv("XDG_RUNTIME_DIR", m_tmp.filePath(QStringLiteral("run")).toUtf8());
        qputenv("XDG_DATA_HOME", m_tmp.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CONFIG_HOME", m_tmp.filePath(QStringLiteral("config")).toUtf8());
        m_socket = m_tmp.filePath(QStringLiteral("run/test.sock"));
        m_server.setProcessChannelMode(QProcess::ForwardedChannels);
        m_server.start(QStringLiteral(ORCH_SERVER_BIN), {QStringLiteral("--demo"), QStringLiteral("--socket"), m_socket});
        QVERIFY(m_server.waitForStarted());
        m_client = new RemoteClient(this);
        QString err = QStringLiteral("not tried");
        for (int i = 0; i < 100 && !err.isEmpty(); ++i) {
            QTest::qWait(100);
            err = m_client->connectTo(m_socket, 5000);
        }
        QVERIFY2(err.isEmpty(), qPrintable(err));
    }

    void cleanupTestCase()
    {
        if (m_client)
            m_client->quitServer();
        if (!m_server.waitForFinished(10000))
            m_server.kill();
    }

    void snapshot()
    {
        QVERIFY(app());
        QVERIFY(app()->agents()->count() >= 5);
        QVERIFY(app()->workspace());
        QTRY_VERIFY(!app()->workspace()->projects().isEmpty()); // computed shortly after the start
        QVERIFY(!app()->tiers().isEmpty());
        Agent *a = firstAgent(QStringLiteral("orchestrator"));
        QVERIFY(a);
        QVERIFY(!a->name().isEmpty());
        QCOMPARE(app()->agentById(a->id()), a);
        QCOMPARE(app()->agents()->indexOf(a->id()), 0);
        QVERIFY(!app()->agents()->childrenOf(a->id()).isEmpty());
        QCOMPARE(app()->agents()->rowMap(0).value(QStringLiteral("agentId")).toString(), a->id());
    }

    void lazyTranscript()
    {
        Agent *a = firstAgent(QStringLiteral("orchestrator"));
        TranscriptModel *t = a->transcript();
        QVERIFY(t);
        t->ensureLoaded(true);
        QVERIFY(t->isLoaded());
        QVERIFY(t->count() > 3);
        const QVariantMap first = t->get(0);
        QVERIFY(first.contains(QStringLiteral("kind")));
        QCOMPARE(t->indexOfId(first.value(QStringLiteral("itemId")).toString()), 0);
        QVERIFY(t->data(t->index(0), t->roleNames().key("text")).isValid());
    }

    void calls()
    {
        QVERIFY(!app()->modelsFor(QStringLiteral("claude")).isEmpty());
        QCOMPARE(app()->setting(QStringLiteral("test/missing"), 42).toInt(), 42);
        // a void call, then a query: the query sees the call's effect
        app()->setSetting(QStringLiteral("test/key"), QStringLiteral("value"));
        QCOMPARE(app()->setting(QStringLiteral("test/key")).toString(), QStringLiteral("value"));
        // cached query: invalidated by our own write
        app()->setSetting(QStringLiteral("test/key"), QStringLiteral("other"));
        QCOMPARE(app()->setting(QStringLiteral("test/key")).toString(), QStringLiteral("other"));
        // an object argument and an object result
        Agent *orch = firstAgent(QStringLiteral("orchestrator"));
        QVERIFY(!app()->workerModelMenu(orch).isEmpty());
        // …and the clone with the extra flag, as the spawn picker calls it (outside models included)
        const QVariantList picker = app()->workerModelMenu(orch, true);
        QVERIFY(picker.size() >= app()->workerModelMenu(orch).size());
        for (const QVariant &v : picker)
            QVERIFY(v.toMap().contains(QStringLiteral("allowed")));
        QCOMPARE(app()->workspace()->projectFor(orch->cwd()), orch->projectPath());
    }

    void markdownExport()
    {
        Agent *a = firstAgent(QStringLiteral("orchestrator"));
        QVERIFY(a);
        TranscriptModel *t = a->transcript();
        t->ensureLoaded(true);
        // the whole conversation, as the header menu / palette / TxRow ask for it
        const QString md = t->toMarkdown();
        QVERIFY(md.contains(QStringLiteral("## You")));
        QVERIFY(md.contains(QStringLiteral("## Assistant")));
        QVERIFY(md.endsWith(QLatin1Char('\n')));
        // a row range is a slice of it
        const int first = t->indexOfId(t->get(0).value(QStringLiteral("itemId")).toString());
        QCOMPARE(first, 0);
        const QString tail = t->toMarkdown(first, t->count() - 1);
        QCOMPARE(tail, md);
        // and it lands in a file the user picked — the UI passes the file dialog's file:// URL
        const QString path = m_tmp.path() + QStringLiteral("/conversation.md");
        QCOMPARE(app()->saveTextFile(QUrl::fromLocalFile(path).toString(), md), path);
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(f.readAll()), md);
        QCOMPARE(app()->saveTextFile(path, md), path); // a plain path works too
        QCOMPARE(app()->saveTextFile(QString(), md), QString()); // no path, nothing written
    }

    void writes()
    {
        Agent *a = firstAgent(QStringLiteral("worker"));
        QVERIFY(a);
        QSignalSpy names(a, &Agent::nameChanged);
        a->setName(QStringLiteral("renamed-worker"));
        QCOMPARE(a->name(), QStringLiteral("renamed-worker")); // at once
        QCOMPARE(names.count(), 1);
        // the server agrees, and the agent list row follows
        const int row = app()->agents()->indexOf(a->id());
        QTRY_COMPARE(app()->agents()->rowMap(row).value(QStringLiteral("name")).toString(), QStringLiteral("renamed-worker"));
        QCOMPARE(a->name(), QStringLiteral("renamed-worker"));

        QSignalSpy current(app(), &AppController::currentAgentChanged);
        app()->setCurrentAgent(a);
        QCOMPARE(app()->currentAgent(), a);
        QVERIFY(a->transcript()->isLoaded()); // made current: its conversation is here
        QCOMPARE(current.count(), 1);
        QTest::qWait(200);
        QCOMPARE(app()->currentAgent(), a);
        QCOMPARE(current.count(), 1); // the server's confirmation changes nothing
    }

    void signalsWithArguments()
    {
        QSignalSpy ready(app()->workspace(), &Workspace::branchesReady);
        app()->workspace()->refreshBranches(m_tmp.path());
        QTRY_COMPARE(ready.count(), 1);
        QCOMPARE(ready.first().at(0).toString(), m_tmp.path());
    }

    void jsCallback()
    {
        QJSEngine js;
        QJSEngine::setObjectOwnership(app(), QJSEngine::CppOwnership);
        js.newQObject(app()); // the client calls callbacks through the engine its root lives in
        QJSValue box = js.newObject();
        js.globalObject().setProperty(QStringLiteral("box"), box);
        const QJSValue fn = js.evaluate(QStringLiteral("(function (r) { box.got = r; })"));
        app()->workspace()->cleanupMerged(m_tmp.path(), fn);
        QTRY_VERIFY(!box.property(QStringLiteral("got")).isUndefined());
        QVERIFY(box.property(QStringLiteral("got")).hasProperty(QStringLiteral("removed")));
    }

    void modelUpdates()
    {
        SpawnQueue *q = app()->spawnQueue();
        QVERIFY(q->count() > 0);
        const QString pid = q->get(0).value(QStringLiteral("proposalId")).toString();
        QSignalSpy changed(q, &QAbstractItemModel::dataChanged);
        q->setEffort(pid, QStringLiteral("low"));
        QTRY_COMPARE(q->get(0).value(QStringLiteral("effort")).toString(), QStringLiteral("low"));
        QVERIFY(changed.count() >= 1);
        QCOMPARE(q->pendingFor({}), app()->spawnQueue()->pendingFor({}));

        Backlogs *b = app()->backlogs();
        QSignalSpy items(b, &Backlogs::itemsChanged);
        const QString id = b->createBacklog({{QStringLiteral("name"), QStringLiteral("t")}, {QStringLiteral("projectPath"), m_tmp.path()}});
        QVERIFY(!id.isEmpty());
        QCOMPARE(b->addItems(id, {QStringLiteral("one"), QStringLiteral("two")}), 2);
        QCOMPARE(b->items(id).size(), 2);
        QTRY_VERIFY(items.count() >= 1);
        QTRY_VERIFY(std::any_of(b->backlogs().cbegin(), b->backlogs().cend(), [&](const QVariant &x) { return x.toMap().value(QStringLiteral("id")) == id; }));
    }

    void removal()
    {
        Agent *w = nullptr;
        for (int i = 0; i < app()->agents()->count(); ++i)
            if (Agent *a = app()->agents()->at(i); a && a->role() == QLatin1String("standalone") && a->parentId().isEmpty())
                w = a;
        QVERIFY(w);
        const QString id = w->id();
        const int before = app()->agents()->count();
        QPointer<Agent> gone = w;
        app()->removeAgent(id, false);
        QTRY_COMPARE(app()->agents()->count(), before - 1);
        QTRY_VERIFY(!gone);
        QCOMPARE(app()->agentById(id), nullptr);
    }

    void reconnectKeepsProxies()
    {
        Agent *a = firstAgent(QStringLiteral("orchestrator"));
        QPointer<Agent> keep = a;
        QPointer<TranscriptModel> transcript = a->transcript();
        const int rows = transcript->count();
        m_client->disconnectFromServer();
        QVERIFY(!m_client->isConnected());
        QCOMPARE(app()->agents()->count() > 0, true); // the mirror stays up while disconnected
        QVERIFY(m_client->connectTo(m_socket, 5000).isEmpty());
        QVERIFY(keep);
        QCOMPARE(firstAgent(QStringLiteral("orchestrator")), keep.data());
        QVERIFY(transcript);
        QCOMPARE(transcript->count(), rows); // old rows stay until the new ones are here
        transcript->ensureLoaded(true);
        QTRY_COMPARE(transcript->count(), rows);
    }
};

QTEST_MAIN(TestRemote)
#include "tst_remote.moc"

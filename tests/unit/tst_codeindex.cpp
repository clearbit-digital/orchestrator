// The code index: the structural extractor (CodeParse), ranking and the agent tools (CodeIndex), summaries
// by the cheap model and their regeneration after big changes, ask_files, and the token-savings lines.
// No model is called: cheap_model_stub.py stands in for `claude -p`.
#include "Agent.h"
#include "AppController.h"
#include "CodeIndex.h"
#include "CodeParse.h"
#include "OrchestrationHub.h"
#include "TranscriptModel.h"
#include "hubclient.h"
#include "testenv.h"

#include <QJsonArray>
#include <QtTest>

using CodeParse::FileParse;
using CodeParse::Symbol;

static const Symbol *find(const FileParse &fp, const QString &qualified)
{
    for (const Symbol &s : fp.symbols)
        if (s.qualified == qualified)
            return &s;
    return nullptr;
}

static QString kinds(const FileParse &fp)
{
    QStringList out;
    for (const Symbol &s : fp.symbols)
        out << QStringLiteral("%1 %2 %3-%4").arg(s.kind, s.qualified).arg(s.line).arg(s.endLine);
    return out.join(QLatin1Char('\n'));
}

static void writeFile(const QString &path, const QString &text)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(text.toUtf8());
}

static int countLines(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    return int(f.readAll().count('\n'));
}

class TestCodeIndex : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    QString repo;
    QString stubLog;

    Agent *makeAgent(const QString &role = QStringLiteral("standalone"))
    {
        Agent::Options o;
        o.engine = QStringLiteral("cmd");
        o.role = role;
        o.cwd = repo;
        o.permissionMode = QStringLiteral("ask");
        return app->spawn(o, /*start=*/false);
    }
    static bool waitFor(const std::function<bool()> &cond, int ms = 20000)
    {
        QElapsedTimer t;
        t.start();
        while (!cond() && t.elapsed() < ms)
            QTest::qWait(20);
        return cond();
    }
    void waitIdle() { QVERIFY(waitFor([this] { return !app->codeIndex()->busy(); })); }
    int stubCalls() const { return countLines(stubLog); }
    QVariantMap projectInfo() const
    {
        for (const QVariant &v : app->codeIndex()->projects())
            if (v.toMap().value(QStringLiteral("path")).toString() == repo)
                return v.toMap();
        return {};
    }
    // A finished turn of `a` that edited / wrote `path` (relative to the repo).
    void fakeTurn(Agent *a, const QString &kind, const QString &path)
    {
        a->setStatus(QStringLiteral("busy"));
        TranscriptItem it;
        it.kind = QStringLiteral("tool");
        it.toolName = kind == QLatin1String("read") ? QStringLiteral("Read") : QStringLiteral("Write");
        it.toolKind = kind;
        it.toolStatus = QStringLiteral("done");
        it.toolDetail = {{QStringLiteral("file_path"), repo + QLatin1Char('/') + path}};
        it.timestamp = QDateTime::currentDateTime().addSecs(1);
        a->transcript()->append(it);
        a->setStatus(QStringLiteral("idle"));
    }

private slots:
    void initTestCase()
    {
        TestEnv::isolateApp();
        stubLog = TestEnv::root() + QStringLiteral("/cheap-stub.log");
        qputenv("STUB_LOG", QFile::encodeName(stubLog));
        const QString stub = TestEnv::root() + QStringLiteral("/cheap_model_stub.py");
        QVERIFY(QFile::copy(QStringLiteral(ORCH_UNIT_DIR "/cheap_model_stub.py"), stub));
        QFile(stub).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("ORCH_CHEAP_MODEL_PROGRAM", QFile::encodeName(stub));
        app = AppController::instance();
        app->setSetting(QStringLiteral("codeIndex/engine"), QStringLiteral("claude"));
        app->setSetting(QStringLiteral("codeIndex/model"), QStringLiteral("haiku"));
        repo = TestEnv::makeRepo(QStringLiteral("billing"));

        // A small project: C++ that calls across files, QML, Python, docs and a test.
        QString invoice = QStringLiteral("#include \"discount.h\"\n\n// Invoices: totals with discounts applied.\n"
                                         "double computeInvoiceTotal(const Invoice &inv)\n{\n    double sum = 0;\n"
                                         "    for (const Line &l : inv.lines)\n        sum += l.price * l.quantity;\n"
                                         "    return applyDiscount(sum, inv.customer);\n}\n\n"
                                         "class InvoicePrinter\n{\npublic:\n    void print(const Invoice &inv) const;\n};\n\n"
                                         "void InvoicePrinter::print(const Invoice &inv) const\n{\n    printf(\"%f\", computeInvoiceTotal(inv));\n}\n");
        for (int i = 0; i < 40; ++i)
            invoice += QStringLiteral("\n// helper number %1 keeps the ledger column widths in sync\nint ledgerHelper%1(int w)\n{\n    return w * %1 + 3;\n}\n").arg(i);
        writeFile(repo + QStringLiteral("/src/billing/invoice.cpp"), invoice);
        writeFile(repo + QStringLiteral("/src/billing/discount.h"), QStringLiteral("#pragma once\ndouble applyDiscount(double amount, const Customer &c);\n"));
        QString discount = QStringLiteral("#include \"discount.h\"\n\n// Loyal customers get 10% off.\ndouble applyDiscount(double amount, const Customer &c)\n{\n"
                                          "    if (c.loyal)\n        return amount * 0.9;\n    return amount;\n}\n");
        for (int i = 0; i < 30; ++i)
            discount += QStringLiteral("\nstatic double tierRate%1(double a)\n{\n    return a * 0.0%1;\n}\n").arg(i);
        writeFile(repo + QStringLiteral("/src/billing/discount.cpp"), discount);
        writeFile(repo + QStringLiteral("/src/ui/TotalsPanel.qml"),
                  QStringLiteral("import QtQuick\n\nItem {\n    id: root\n    property real total: 0\n    signal refreshed()\n\n"
                                 "    function refreshTotals() {\n        total = Billing.computeInvoiceTotal(current)\n        refreshed()\n    }\n\n"
                                 "    Text {\n        id: label\n        text: root.total\n    }\n}\n"));
        writeFile(repo + QStringLiteral("/tools/report.py"),
                  QStringLiteral("import os\n\nclass Report:\n    \"\"\"Monthly revenue report.\"\"\"\n\n    def render(self, rows):\n"
                                 "        return '\\n'.join(str(r) for r in rows)\n\n\ndef main():\n    print(Report().render([1, 2]))\n"));
        writeFile(repo + QStringLiteral("/README.md"), QStringLiteral("# Billing\n\nInvoices and discounts.\n\n## Building\n\nRun make.\n"));
        writeFile(repo + QStringLiteral("/tests/test_invoice.py"),
                  QStringLiteral("def test_total():\n    assert computeInvoiceTotal(make()) == 9\n"));
    }

    // ---- extractor ------------------------------------------------------------------------------

    void parseCpp()
    {
        const QString h = QStringLiteral(
            "#pragma once\n#include \"Base.h\"\n\nclass Q_CORE_EXPORT Widget : public Base\n{\n    Q_OBJECT\n"
            "    Q_PROPERTY(int size READ size NOTIFY sizeChanged)\npublic:\n    explicit Widget(QObject *parent = nullptr);\n"
            "    int size() const { return m_size; }\n    Q_INVOKABLE void grow(int by);\nsignals:\n    void sizeChanged();\n"
            "private:\n    int m_size{0};\n};\n");
        const FileParse fh = CodeParse::parse(QStringLiteral("Widget.h"), h);
        QVERIFY2(find(fh, QStringLiteral("Widget")), qPrintable(kinds(fh)));
        QCOMPARE(find(fh, QStringLiteral("Widget"))->kind, QStringLiteral("class"));
        QCOMPARE(find(fh, QStringLiteral("Widget"))->endLine, 16);
        QVERIFY2(find(fh, QStringLiteral("Widget::size")), qPrintable(kinds(fh)));
        QCOMPARE(find(fh, QStringLiteral("Widget::grow"))->kind, QStringLiteral("decl"));
        QCOMPARE(find(fh, QStringLiteral("Widget::sizeChanged"))->kind, QStringLiteral("signal"));
        QCOMPARE(find(fh, QStringLiteral("Widget::Widget"))->kind, QStringLiteral("decl"));
        QVERIFY(fh.imports.contains(QStringLiteral("Base.h")));

        const QString cpp = QStringLiteral(
            "#include \"Widget.h\"\n\nnamespace {\nint helper(const QStringList &l = {})\n{\n    return l.size();\n}\n}\n\n"
            "Widget::Widget(QObject *parent)\n    : Base(parent)\n    , m_list{1, 2}\n{\n    connect(this, &Widget::sizeChanged, this, [this] {\n"
            "        grow(1);\n    });\n}\n\nvoid Widget::grow(int by)\n{\n    struct winsize ws {};\n    m_size += by + helper();\n    emit sizeChanged();\n}\n");
        const FileParse fc = CodeParse::parse(QStringLiteral("Widget.cpp"), cpp);
        QVERIFY2(find(fc, QStringLiteral("helper")), qPrintable(kinds(fc)));
        const Symbol *ctor = find(fc, QStringLiteral("Widget::Widget"));
        QVERIFY2(ctor, qPrintable(kinds(fc)));
        QCOMPARE(ctor->line, 10);
        QCOMPARE(ctor->endLine, 17);
        QCOMPARE(ctor->signature, QStringLiteral("Widget::Widget(QObject *parent)"));
        const Symbol *grow = find(fc, QStringLiteral("Widget::grow"));
        QVERIFY(grow);
        QCOMPARE(grow->kind, QStringLiteral("method"));
        QCOMPARE(grow->line, 19);
        QCOMPARE(grow->endLine, 24);
        QVERIFY(grow->refs.contains(QStringLiteral("helper")));
        QVERIFY(grow->refs.contains(QStringLiteral("sizeChanged")));
        // what it calls (a function's references have to be calls): helper(), emit sizeChanged() — not m_size
        QVERIFY(grow->calls.contains(QStringLiteral("helper")));
        QVERIFY(grow->calls.contains(QStringLiteral("sizeChanged")));
        QVERIFY(!grow->calls.contains(QStringLiteral("m_size")));
        QVERIFY(ctor->calls.contains(QStringLiteral("sizeChanged"))); // &Widget::sizeChanged
        QCOMPARE(fc.symbols.size(), 3); // no lambda, no local struct
    }

    void parsePython()
    {
        const QString py = QStringLiteral(
            "import os\nfrom .util import thing\n\n@dataclass\nclass Store:\n    \"\"\"Keeps { things }.\"\"\"\n\n    def get(self,\n"
            "            key):\n        return self.d[key]\n\n    async def put(self, key, value):\n        def inner():\n            pass\n"
            "        inner()\n\n\ndef main():\n    Store().get('x')\n");
        const FileParse fp = CodeParse::parse(QStringLiteral("store.py"), py);
        QCOMPARE(find(fp, QStringLiteral("Store"))->kind, QStringLiteral("class"));
        QCOMPARE(find(fp, QStringLiteral("Store"))->endLine, 15);
        const Symbol *get = find(fp, QStringLiteral("Store.get"));
        QVERIFY2(get, qPrintable(kinds(fp)));
        QCOMPARE(get->kind, QStringLiteral("method"));
        QCOMPARE(get->endLine, 10);
        QCOMPARE(get->signature, QStringLiteral("def get(self, key)"));
        QVERIFY(find(fp, QStringLiteral("Store.put.inner")));
        QCOMPARE(find(fp, QStringLiteral("main"))->line, 18);
        QVERIFY(find(fp, QStringLiteral("main"))->refs.contains(QStringLiteral("Store")));
        QVERIFY(fp.imports.contains(QStringLiteral(".util")));
    }

    void parseJsTs()
    {
        const QString ts = QStringLiteral(
            "import { x } from './x';\n\nexport interface Props {\n  name: string;\n  onClick(): void;\n}\n\n"
            "export class Panel extends Base {\n  constructor(p: Props) {\n    super(p);\n  }\n  async load(id: string): Promise<void> {\n"
            "    const handler = { get(k) { return k; } };\n    items.forEach(i => { use(i); });\n  }\n}\n\n"
            "export const render = (p: Props) => {\n  return h(p);\n};\n\nexport default function (cmd) {\n  const send = obj => {\n"
            "    cmd.send(obj);\n  };\n}\n");
        const FileParse fp = CodeParse::parse(QStringLiteral("panel.ts"), ts);
        QVERIFY2(find(fp, QStringLiteral("Props.onClick")), qPrintable(kinds(fp)));
        QCOMPARE(find(fp, QStringLiteral("Panel"))->kind, QStringLiteral("class"));
        QVERIFY(find(fp, QStringLiteral("Panel.constructor")));
        QCOMPARE(find(fp, QStringLiteral("Panel.load"))->endLine, 15);
        QVERIFY(!find(fp, QStringLiteral("Panel.load.get"))); // an object literal's method isn't a definition
        QCOMPARE(find(fp, QStringLiteral("render"))->kind, QStringLiteral("function"));
        QVERIFY(find(fp, QStringLiteral("default.send")));
        QVERIFY(fp.imports.contains(QStringLiteral("./x")));
    }

    void parseQml()
    {
        const QString qml = QStringLiteral(
            "import QtQuick\n\nRectangle {\n    id: root\n    property int count: 0 // how many\n    readonly property bool big: count > 3\n"
            "    signal picked(var item)\n\n    function bump(n) {\n        count += n\n    }\n\n    MouseArea {\n        id: area\n"
            "        onClicked: { root.bump(1) }\n    }\n    states: [\n        State { name: \"x\" }\n    ]\n}\n");
        const FileParse fp = CodeParse::parse(QStringLiteral("qml/Counter.qml"), qml);
        const Symbol *root = find(fp, QStringLiteral("Counter"));
        QVERIFY2(root, qPrintable(kinds(fp)));
        QCOMPARE(root->kind, QStringLiteral("component"));
        QCOMPARE(root->endLine, 20);
        QCOMPARE(find(fp, QStringLiteral("Counter.count"))->kind, QStringLiteral("property"));
        QVERIFY(find(fp, QStringLiteral("Counter.big")));
        QCOMPARE(find(fp, QStringLiteral("Counter.picked"))->kind, QStringLiteral("signal"));
        QCOMPARE(find(fp, QStringLiteral("Counter.bump"))->endLine, 11);
        const Symbol *area = find(fp, QStringLiteral("Counter.area"));
        QVERIFY2(area, qPrintable(kinds(fp)));
        QCOMPARE(area->line, 13);
        QCOMPARE(area->endLine, 16);
    }

    void parseGoRust()
    {
        const FileParse go = CodeParse::parse(QStringLiteral("srv.go"), QStringLiteral(
            "package main\n\ntype Server struct {\n\tport int\n}\n\nfunc (s *Server) Handle(w http.ResponseWriter) error {\n"
            "\tgo func() {\n\t\ts.log()\n\t}()\n\treturn nil\n}\n\nfunc main() {\n\tnew(Server).Handle(nil)\n}\n"));
        QCOMPARE(find(go, QStringLiteral("Server"))->kind, QStringLiteral("struct"));
        const Symbol *handle = find(go, QStringLiteral("Server.Handle"));
        QVERIFY2(handle, qPrintable(kinds(go)));
        QCOMPARE(handle->endLine, 12);
        QVERIFY(find(go, QStringLiteral("main")));
        QCOMPARE(go.symbols.size(), 3);

        const FileParse rs = CodeParse::parse(QStringLiteral("lib.rs"), QStringLiteral(
            "mod util;\n\npub struct Cache<'a> {\n    data: &'a str,\n}\n\nimpl<'a> Display for Cache<'a> {\n"
            "    fn fmt(&self, f: &mut Formatter) -> Result {\n        write!(f, \"{}\", self.data)\n    }\n}\n\n"
            "pub(crate) fn build() -> Cache<'static> {\n    Cache { data: \"x\" }\n}\n"));
        QVERIFY2(find(rs, QStringLiteral("Cache")), qPrintable(kinds(rs)));
        QVERIFY2(find(rs, QStringLiteral("Cache::fmt")), qPrintable(kinds(rs)));
        QCOMPARE(find(rs, QStringLiteral("build"))->line, 13);
        QVERIFY(rs.imports.contains(QStringLiteral("mod:util")));
    }

    void changeRatios()
    {
        const auto a = CodeParse::lineHashes(QStringLiteral("a\nb\nc\nd\n\n"));
        QCOMPARE(a.size(), 4);
        QCOMPARE(CodeParse::changeRatio(a, CodeParse::lineHashes(QStringLiteral("a\n  b\nc\nd"))), 0.0); // whitespace only
        QCOMPARE(CodeParse::changeRatio(a, CodeParse::lineHashes(QStringLiteral("a\nb\nx\ny"))), 0.5);
        QCOMPARE(CodeParse::changeRatio(a, CodeParse::lineHashes(QStringLiteral("a\nb\nc\nd\ne\nf\ng\nh"))), 0.5); // doubled
        QCOMPARE(CodeParse::changeRatio({}, a), 1.0);
        QCOMPARE(CodeParse::changedLines(a, CodeParse::lineHashes(QStringLiteral("a\nb\nx\ny"))), 4);
        QCOMPARE(CodeParse::queryTerms(QStringLiteral("Where are the permission prompts answered?")),
                 QStringList({QStringLiteral("permission"), QStringLiteral("prompt"), QStringLiteral("answered")}));
        QVERIFY(CodeParse::words(QStringLiteral("requestTitle")).contains(QStringLiteral("requesttitle")));
        QVERIFY(CodeParse::words(QStringLiteral("HTTPServer_port")).contains(QStringLiteral("server")));
    }

    // ---- tools ------------------------------------------------------------------------------------

    void searchRanksDefinitions()
    {
        CodeIndex *ci = app->codeIndex();
        bool ok = false;
        const QString out = ci->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("invoice total with discount")}}, &ok);
        QVERIFY2(ok, qPrintable(out));
        QVERIFY2(!out.contains(QStringLiteral("tokens saved")), qPrintable(out));
        const qsizetype first = out.indexOf(QStringLiteral("\n1. "));
        QVERIFY2(out.mid(first, 80).contains(QStringLiteral("src/billing/invoice.cpp:L4-10 · function computeInvoiceTotal")), qPrintable(out));
        QVERIFY2(out.contains(QStringLiteral("return applyDiscount(sum, inv.customer);")), qPrintable(out)); // code inlined
        // the test that calls it ranks below the definition, though it shares the name
        const QString byName = ci->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("computeInvoiceTotal")}}, &ok);
        QVERIFY2(byName.indexOf(QStringLiteral("src/billing/invoice.cpp")) < byName.indexOf(QStringLiteral("tests/test_invoice.py")) || !byName.contains(QStringLiteral("tests/")), qPrintable(byName));
        // path filter
        const QString ui = ci->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("total")}, {QStringLiteral("path"), QStringLiteral("src/ui")}}, &ok);
        QVERIFY2(ok && ui.contains(QStringLiteral("TotalsPanel.qml")) && !ui.contains(QStringLiteral("invoice.cpp")), qPrintable(ui));
    }

    void outlineReferencesMap()
    {
        CodeIndex *ci = app->codeIndex();
        bool ok = false;
        const QString outline = ci->runToolSync(repo, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("invoice.cpp")}}, &ok);
        QVERIFY2(ok, qPrintable(outline));
        QVERIFY2(outline.contains(QStringLiteral("src/billing/invoice.cpp · C++ ·")), qPrintable(outline));
        QVERIFY2(outline.contains(QStringLiteral("L4-10  function double computeInvoiceTotal(const Invoice &inv)")), qPrintable(outline));
        QVERIFY2(outline.contains(QStringLiteral("Imports: src/billing/discount.h")), qPrintable(outline));
        QVERIFY(!outline.contains(QStringLiteral("tokens saved")));

        const QString refs = ci->runToolSync(repo, QStringLiteral("find_references"), {{QStringLiteral("symbol"), QStringLiteral("applyDiscount")}}, &ok);
        QVERIFY2(ok, qPrintable(refs));
        QVERIFY2(refs.contains(QStringLiteral("function computeInvoiceTotal (L4-10):")), qPrintable(refs));
        QVERIFY2(refs.contains(QStringLiteral("L9  return applyDiscount(sum, inv.customer);")), qPrintable(refs));
        QVERIFY2(refs.contains(QStringLiteral("Defined at:")), qPrintable(refs));

        const QString blast = ci->runToolSync(repo, QStringLiteral("find_references"),
                                              {{QStringLiteral("symbol"), QStringLiteral("applyDiscount")}, {QStringLiteral("depth"), 3}}, &ok);
        QVERIFY2(ok && blast.contains(QStringLiteral("Level 1 — used by")) && blast.contains(QStringLiteral("computeInvoiceTotal")), qPrintable(blast));
        QVERIFY2(blast.contains(QStringLiteral("Level 2")) && blast.contains(QStringLiteral("InvoicePrinter::print")), qPrintable(blast));

        const QString callees = ci->runToolSync(repo, QStringLiteral("find_references"),
                                                {{QStringLiteral("symbol"), QStringLiteral("computeInvoiceTotal")}, {QStringLiteral("direction"), QStringLiteral("out")}}, &ok);
        QVERIFY2(ok && callees.contains(QStringLiteral("applyDiscount")), qPrintable(callees));

        const QString map = ci->runToolSync(repo, QStringLiteral("code_map"), {}, &ok);
        QVERIFY2(ok && map.contains(QStringLiteral("src/billing/ — 3 files")) && map.contains(QStringLiteral("Most referenced:")), qPrintable(map));
    }

    void mapNeighboursAndFeatures()
    {
        CodeIndex *ci = app->codeIndex();
        bool ok = false;
        // a parameter that shares a function's name is not a use of the function
        writeFile(repo + QStringLiteral("/src/billing/ledger.cpp"),
                  QStringLiteral("// Ledger columns.\nint ledgerWidth(int computeInvoiceTotal)\n{\n    return computeInvoiceTotal * 2;\n}\n"));
        ci->rebuild(repo);
        waitIdle();
        QVERIFY(ci->runToolSync(repo, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("ledger.cpp")}}, &ok).contains(QStringLiteral("ledgerWidth")));
        const QString near = ci->runToolSync(repo, QStringLiteral("code_map"), {{QStringLiteral("path"), QStringLiteral("src/billing/invoice.cpp")}}, &ok);
        QVERIFY2(ok && near.contains(QStringLiteral("code_map src/billing/invoice.cpp (")), qPrintable(near));
        const qsizetype usedBy = near.indexOf(QStringLiteral("Used by"));
        QVERIFY2(near.indexOf(QStringLiteral("Depends on")) >= 0 && usedBy > 0, qPrintable(near));
        QVERIFY2(near.left(usedBy).contains(QStringLiteral("src/billing/discount.h (imported")), qPrintable(near));
        QVERIFY2(near.mid(usedBy).contains(QStringLiteral("src/ui/TotalsPanel.qml")), qPrintable(near)); // QML calls it
        QVERIFY2(!near.contains(QStringLiteral("ledger.cpp")), qPrintable(near));
        // a unique file name works too
        QVERIFY(ci->runToolSync(repo, QStringLiteral("code_map"), {{QStringLiteral("path"), QStringLiteral("discount.cpp")}}, &ok).contains(QStringLiteral("Used by")));

        const QString feature = ci->runToolSync(repo, QStringLiteral("code_map"), {{QStringLiteral("query"), QStringLiteral("invoice totals and discounts")}}, &ok);
        QVERIFY2(ok && feature.contains(QStringLiteral("code_map query \"invoice totals and discounts\"")), qPrintable(feature));
        QVERIFY2(feature.contains(QStringLiteral("src/billing/\n   invoice.cpp")), qPrintable(feature));
        QVERIFY2(feature.contains(QStringLiteral("How they connect")) && feature.contains(QStringLiteral("invoice.cpp → discount")), qPrintable(feature));
        // scoped to a directory
        const QString ui = ci->runToolSync(repo, QStringLiteral("code_map"), {{QStringLiteral("query"), QStringLiteral("totals")}, {QStringLiteral("path"), QStringLiteral("src/ui")}}, &ok);
        QVERIFY2(ok && ui.contains(QStringLiteral("TotalsPanel.qml")) && !ui.contains(QStringLiteral("invoice.cpp")), qPrintable(ui));

        // the map new conversations start with
        const QString map = ci->orientation(repo + QStringLiteral("/src"));
        QVERIFY2(map.startsWith(QStringLiteral("# Project map\n")), qPrintable(map));
        QVERIFY2(map.contains(QStringLiteral("- src/billing/ (4 files): ")), qPrintable(map));
        QVERIFY(map.size() < 2400);
        QVERIFY(ci->orientation(TestEnv::root()).isEmpty()); // not a work tree
        QFile::remove(repo + QStringLiteral("/src/billing/ledger.cpp"));
        ci->rebuild(repo);
        waitIdle();
    }

    void restartUnsticks()
    {
        CodeIndex *ci = app->codeIndex();
        bool ok = false;
        // restarting in the middle of a build abandons it; the new one finishes and the project is usable
        ci->rebuild(repo);
        ci->restartIndexing(repo);
        ci->restartIndexing(repo);
        waitIdle();
        QVariantMap info;
        for (const QVariant &v : ci->projects())
            if (v.toMap().value(QStringLiteral("path")).toString() == repo)
                info = v.toMap();
        QVERIFY(info.value(QStringLiteral("indexed")).toBool());
        QVERIFY(!info.value(QStringLiteral("building")).toBool());
        QVERIFY(ci->runToolSync(repo, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("invoice.cpp")}}, &ok)
                    .contains(QStringLiteral("computeInvoiceTotal")));
        QVERIFY(ok);
        // a folder that isn't a work tree reports why instead of building
        const QVariantMap g = ci->graph(TestEnv::root());
        QVERIFY(g.value(QStringLiteral("notGit")).toBool());
        QVERIFY(!g.value(QStringLiteral("buildError")).toString().isEmpty());
    }

    void toolsThroughTheHub()
    {
        Agent *a = makeAgent();
        HubClient c(app->hubSocket());
        const QJsonObject hello = c.hello(a, app->hub()->tokenFor(a->id()));
        for (const QString &t : CodeIndex::toolNames())
            QVERIFY2(toolNames(hello).contains(t), qPrintable(t));
        QVERIFY(app->hub()->sessionSystemPrompt(a).contains(QStringLiteral("# Code index")));
        QVERIFY(app->hub()->sessionSystemPrompt(a).contains(QStringLiteral("# Project map\nbilling: ")));
        // never deferred behind Claude Code's ToolSearch
        int always = 0;
        for (const QJsonValue &v : app->hub()->sessionToolDefs(a))
            if (v.toObject().value(QStringLiteral("alwaysLoad")).toBool()) {
                QVERIFY(CodeIndex::isTool(v.toObject().value(QStringLiteral("name")).toString()));
                ++always;
            }
        QCOMPARE(always, int(CodeIndex::toolNames().size()));
        const QJsonObject r = c.call(QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("loyal customers discount")}});
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
        QVERIFY(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("applyDiscount")));
        QVERIFY(app->codeIndex()->agentSavings().contains(a->id()));

        // switched off: new agents don't get the tools
        app->setSetting(QStringLiteral("codeIndex/enabled"), false);
        Agent *b = makeAgent();
        HubClient d(app->hubSocket());
        QVERIFY(!toolNames(d.hello(b, app->hub()->tokenFor(b->id()))).contains(QStringLiteral("code_search")));
        app->setSetting(QStringLiteral("codeIndex/enabled"), true);
        app->removeAgent(a->id());
        app->removeAgent(b->id());
    }

    // ---- summaries ---------------------------------------------------------------------------------

    void summariesFromTheCheapModel()
    {
        CodeIndex *ci = app->codeIndex();
        const int before = stubCalls();
        ci->summarize(repo);
        QVERIFY(waitFor([this] { return projectInfo().value(QStringLiteral("summarized")).toInt() > 0 && !app->codeIndex()->busy(); }));
        const QVariantMap info = projectInfo();
        QCOMPARE(info.value(QStringLiteral("summarized")).toInt(), info.value(QStringLiteral("summarizable")).toInt());
        QVERIFY(info.value(QStringLiteral("auto")).toBool());
        QVERIFY(stubCalls() > before);
        QVERIFY(stubCalls() - before <= 3); // small files go together
        QVERIFY(ci->totals().value(QStringLiteral("spentUsd")).toDouble() > 0);

        bool ok = false;
        const QString outline = ci->runToolSync(repo, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("src/billing/discount.cpp")}}, &ok);
        QVERIFY2(outline.contains(QStringLiteral("Summary: Stub summary of src/billing/discount.cpp")), qPrintable(outline));
        QVERIFY2(outline.contains(QStringLiteral("— Does the frobnicate step for applyDiscount.")), qPrintable(outline));
        // summary words feed the search
        const QString hit = ci->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("zebracorn logistics")}}, &ok);
        QVERIFY2(ok && hit.contains(QStringLiteral("Stub summary")), qPrintable(hit));
        // the crux the summary named is what search inlines for a long definition
        const QString crux = ci->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("frobnicate computeInvoiceTotal")}}, &ok);
        QVERIFY2(crux.contains(QStringLiteral("double computeInvoiceTotal")), qPrintable(crux));
        QVERIFY(ci->estimate(repo).value(QStringLiteral("files")).toInt() == 0);
    }

    void bigChangesResummarize()
    {
        Agent *a = makeAgent();
        const QString rel = QStringLiteral("src/billing/discount.cpp");
        QFile f(repo + QLatin1Char('/') + rel);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QString original = QString::fromUtf8(f.readAll());
        f.close();

        // a small edit: the summary stays
        int calls = stubCalls();
        writeFile(repo + QLatin1Char('/') + rel, original + QStringLiteral("\n// one more comment\n"));
        fakeTurn(a, QStringLiteral("edit"), rel);
        QTest::qWait(300);
        waitIdle();
        QCOMPARE(stubCalls(), calls);

        // most of the file rewritten: summarized again, by itself
        QString rewritten = QStringLiteral("#include \"discount.h\"\n\ndouble applyDiscount(double amount, const Customer &c)\n{\n    return amount;\n}\n");
        for (int i = 0; i < 30; ++i)
            rewritten += QStringLiteral("\nstatic double seasonalRate%1(double a)\n{\n    return a / %1.5;\n}\n").arg(i);
        writeFile(repo + QLatin1Char('/') + rel, rewritten);
        fakeTurn(a, QStringLiteral("edit"), rel);
        QVERIFY(waitFor([&] { return stubCalls() == calls + 1 && !app->codeIndex()->busy(); }));
        bool ok = false;
        const QString outline = app->codeIndex()->runToolSync(repo, QStringLiteral("file_outline"), {{QStringLiteral("path"), rel}}, &ok);
        QVERIFY2(outline.contains(QStringLiteral("seasonalRate3")) && outline.contains(QStringLiteral("Does the frobnicate step for seasonalRate3")), qPrintable(outline));
        QVERIFY(!outline.contains(QStringLiteral("predates")));

        // a new file an agent writes gets a summary too
        calls = stubCalls();
        QString fresh = QStringLiteral("// Tax rules.\n");
        for (int i = 0; i < 10; ++i)
            fresh += QStringLiteral("double taxRule%1(double a) { return a * 1.%1; }\n").arg(i);
        writeFile(repo + QStringLiteral("/src/billing/tax.cpp"), fresh);
        fakeTurn(a, QStringLiteral("write"), QStringLiteral("src/billing/tax.cpp"));
        QVERIFY(waitFor([&] { return stubCalls() == calls + 1 && !app->codeIndex()->busy(); }));

        // summaries off: nothing more is generated
        app->codeIndex()->stopSummaries(repo);
        calls = stubCalls();
        writeFile(repo + QLatin1Char('/') + rel, original);
        fakeTurn(a, QStringLiteral("edit"), rel);
        QTest::qWait(500);
        waitIdle();
        QCOMPARE(stubCalls(), calls);
        const QString stale = app->codeIndex()->runToolSync(repo, QStringLiteral("file_outline"), {{QStringLiteral("path"), rel}}, &ok);
        QVERIFY2(stale.contains(QStringLiteral("[summary predates edits")), qPrintable(stale));
        app->removeAgent(a->id());
    }

    void failuresBackOffAndShow()
    {
        CodeIndex *ci = app->codeIndex();
        const QString rel = QStringLiteral("tools/report.py");
        // the CLI fails outright (missing, mid-update): the file stays queued, the index backs off and says why
        qputenv("STUB_FAIL", "1");
        int calls = stubCalls();
        ci->summarizeFile(repo, rel);
        QVERIFY(waitFor([&] { return projectInfo().value(QStringLiteral("state")).toString() == QLatin1String("waiting"); }));
        QVariantMap info = projectInfo();
        QCOMPARE(info.value(QStringLiteral("queued")).toInt(), 1);
        QVERIFY2(info.value(QStringLiteral("error")).toString().contains(QStringLiteral("trying again at")), qPrintable(info.value(QStringLiteral("error")).toString()));
        QVERIFY(info.value(QStringLiteral("retryAt")).toDateTime() > QDateTime::currentDateTime());
        QTest::qWait(500);
        QCOMPARE(stubCalls(), calls + 1); // no storm of calls while waiting
        // fixed: Resume carries on right away
        qunsetenv("STUB_FAIL");
        ci->resumeSummaries(repo);
        QVERIFY(waitFor([&] { return projectInfo().value(QStringLiteral("queued")).toInt() == 0 && !ci->busy(); }));
        info = projectInfo();
        QVERIFY(info.value(QStringLiteral("error")).toString().isEmpty());
        QCOMPARE(info.value(QStringLiteral("recent")).toList().value(0).toMap().value(QStringLiteral("path")).toString(), rel);

        // the reply leaves a file out twice: it's listed as failed, and Retry queues it again
        qputenv("STUB_SKIP", "report.py");
        calls = stubCalls();
        ci->summarizeFile(repo, rel);
        QVERIFY(waitFor([&] { return projectInfo().value(QStringLiteral("failed")).toInt() == 1 && !ci->busy(); }));
        QCOMPARE(stubCalls(), calls + 2);
        QCOMPARE(projectInfo().value(QStringLiteral("failedFiles")).toList().value(0).toMap().value(QStringLiteral("path")).toString(), rel);
        qunsetenv("STUB_SKIP");
        ci->retryFailed(repo);
        QVERIFY(waitFor([&] { return projectInfo().value(QStringLiteral("failed")).toInt() == 0 && !ci->busy(); }));
    }

    void askFiles()
    {
        Agent *a = makeAgent();
        a->addInputPricing(0.003, 1000); // $3 per million input tokens
        HubClient c(app->hubSocket());
        QVERIFY(c.hello(a, app->hub()->tokenFor(a->id())).value(QStringLiteral("ok")).toBool());
        const int calls = stubCalls();
        const QJsonObject args{{QStringLiteral("paths"), QJsonArray{QStringLiteral("src/billing/invoice.cpp")}},
                               {QStringLiteral("question"), QStringLiteral("Which function sums the invoice lines?")}};
        const QJsonObject r = c.call(QStringLiteral("ask_files"), args);
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
        const QString text = r.value(QStringLiteral("text")).toString();
        QVERIFY2(!text.contains(QStringLiteral("tokens saved")), qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("ANSWER (stub): Which function sums the invoice lines?")));
        QCOMPARE(stubCalls(), calls + 1);
        const QVariantMap mine = app->codeIndex()->agentSavings().value(a->id()).toMap();
        QVERIFY(mine.value(QStringLiteral("tokens")).toDouble() > 0);
        QVERIFY(mine.value(QStringLiteral("usd")).toDouble() > 0);
        QVERIFY(mine.value(QStringLiteral("spentUsd")).toDouble() > 0);

        // once the agent has read the file whole, the model isn't asked
        fakeTurn(a, QStringLiteral("read"), QStringLiteral("src/billing/invoice.cpp"));
        const QJsonObject again = c.call(QStringLiteral("ask_files"), args);
        QVERIFY2(again.value(QStringLiteral("text")).toString().contains(QStringLiteral("Already in your context")), qPrintable(QJsonDocument(again).toJson()));
        QCOMPARE(stubCalls(), calls + 1);

        // outside the project: refused
        const QJsonObject outside = c.call(QStringLiteral("ask_files"), {{QStringLiteral("paths"), QJsonArray{QStringLiteral("/etc/hostname")}},
                                                                         {QStringLiteral("question"), QStringLiteral("x")}});
        QCOMPARE(outside.value(QStringLiteral("ok")).toBool(true), false);
        app->removeAgent(a->id());
    }

    void graphForThePage()
    {
        CodeIndex *ci = app->codeIndex();
        QVariantMap g = ci->graph(repo);
        QVERIFY(waitFor([&] { g = ci->graph(repo); return g.value(QStringLiteral("indexed")).toBool() && !g.value(QStringLiteral("layingOut")).toBool(); }));
        const QVariantList nodes = g.value(QStringLiteral("nodes")).toList();
        QCOMPARE(nodes.size(), g.value(QStringLiteral("files")).toInt());
        int invoice = -1, discountH = -1;
        for (int i = 0; i < nodes.size(); ++i) {
            const QVariantMap n = nodes.at(i).toMap();
            QVERIFY(n.value(QStringLiteral("x")).toDouble() >= 0 && n.value(QStringLiteral("x")).toDouble() <= 1000);
            if (n.value(QStringLiteral("path")).toString() == QLatin1String("src/billing/invoice.cpp"))
                invoice = i;
            if (n.value(QStringLiteral("path")).toString() == QLatin1String("src/billing/discount.h"))
                discountH = i;
        }
        QVERIFY(invoice >= 0 && discountH >= 0);
        bool linked = false;
        for (const QVariant &e : g.value(QStringLiteral("edges")).toList()) {
            const QVariantList l = e.toList();
            linked = linked || (qMin(l.at(0).toInt(), l.at(1).toInt()) == qMin(invoice, discountH) && qMax(l.at(0).toInt(), l.at(1).toInt()) == qMax(invoice, discountH));
        }
        QVERIFY(linked); // the #include and the call
        QVERIFY(!g.value(QStringLiteral("groups")).toList().isEmpty());

        const QVariantMap d = ci->fileDetails(repo, QStringLiteral("src/billing/invoice.cpp"));
        QVERIFY(d.value(QStringLiteral("summary")).toString().startsWith(QStringLiteral("Stub summary")));
        QVERIFY(d.value(QStringLiteral("imports")).toStringList().contains(QStringLiteral("src/billing/discount.h")));
        bool usesDiscount = false;
        for (const QVariant &u : d.value(QStringLiteral("uses")).toList())
            usesDiscount = usesDiscount || u.toMap().value(QStringLiteral("path")).toString().startsWith(QStringLiteral("src/billing/discount"));
        QVERIFY(usesDiscount);
        QVERIFY(d.value(QStringLiteral("definitions")).toList().size() > 40);

        const QVariantList hits = ci->search(repo, QStringLiteral("applyDiscount"));
        QVERIFY(!hits.isEmpty());
        QCOMPARE(hits.first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("applyDiscount"));
        QVERIFY(!ci->hotspots(repo).isEmpty());
    }

    void submodulesAreMapped()
    {
        const QString lib = TestEnv::makeRepo(QStringLiteral("libgreet"));
        writeFile(lib + QStringLiteral("/greet.h"), QStringLiteral("#pragma once\nint greetTwice(int n);\n"));
        writeFile(lib + QStringLiteral("/greet.cpp"), QStringLiteral("#include \"greet.h\"\nint greetTwice(int n)\n{\n    return n * 2;\n}\n"));
        TestEnv::git(lib, {QStringLiteral("add"), QStringLiteral(".")});
        TestEnv::git(lib, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("greet")});
        const QString host = TestEnv::makeRepo(QStringLiteral("hostapp"));
        writeFile(host + QStringLiteral("/main.cpp"), QStringLiteral("int main()\n{\n    return 0;\n}\n"));
        TestEnv::git(host, {QStringLiteral("-c"), QStringLiteral("protocol.file.allow=always"), QStringLiteral("submodule"), QStringLiteral("add"), QStringLiteral("-q"),
                            lib, QStringLiteral("third_party/greet")});

        CodeIndex *ci = app->codeIndex();
        QVariantMap g;
        QVERIFY(waitFor([&] { g = ci->graph(host); return g.value(QStringLiteral("indexed")).toBool() && !g.value(QStringLiteral("layingOut")).toBool(); }));
        QStringList paths;
        for (const QVariant &n : g.value(QStringLiteral("nodes")).toList())
            paths << n.toMap().value(QStringLiteral("path")).toString();
        QVERIFY(paths.contains(QStringLiteral("main.cpp")));
        QVERIFY(paths.contains(QStringLiteral("third_party/greet/greet.cpp")));
        QVERIFY(paths.contains(QStringLiteral("third_party/greet/greet.h")));
    }

    void folderOfRepos()
    {
        // A folder that isn't a repository, with repositories in it (one a level further down) and a loose file: one
        // tree, each repository listed by its own git; the tools look in all of them or some.
        const QString work = TestEnv::root() + QStringLiteral("/work");
        QDir(work).removeRecursively();
        const bool haveGit = !QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty();
        auto repoIn = [&](const QString &name) {
            const QString dir = work + QLatin1Char('/') + name;
            QDir().mkpath(dir);
            TestEnv::git(dir, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
            QDir().mkpath(dir + QStringLiteral("/.git")); // without git (walked) a repository all the same
            return dir;
        };
        const QString shop = repoIn(QStringLiteral("shop"));
        const QString pricing = repoIn(QStringLiteral("pricing"));
        const QString web = repoIn(QStringLiteral("clients/web"));
        writeFile(shop + QStringLiteral("/src/cart.cpp"),
                  QStringLiteral("double cartTotal(double net)\n{\n    return priceWithTax(net);\n}\n"));
        writeFile(shop + QStringLiteral("/src/format.cpp"),
                  QStringLiteral("std::string formatMoney(double v)\n{\n    return std::to_string(v) + \" EUR\";\n}\n"));
        writeFile(shop + QStringLiteral("/.gitignore"), QStringLiteral("generated/\n"));
        writeFile(shop + QStringLiteral("/generated/cache.cpp"), QStringLiteral("double cartTotalCached()\n{\n    return 0;\n}\n"));
        writeFile(pricing + QStringLiteral("/src/tax.cpp"), QStringLiteral("double priceWithTax(double p)\n{\n    return p * 1.2;\n}\n"));
        writeFile(pricing + QStringLiteral("/src/money.cpp"),
                  QStringLiteral("std::string formatMoney(double v)\n{\n    return std::to_string(v);\n}\n"));
        writeFile(web + QStringLiteral("/web.ts"), QStringLiteral("export function renderCart(total: number) {\n    return `${total}`\n}\n"));
        writeFile(work + QStringLiteral("/notes.md"), QStringLiteral("# Notes\n\nThe shop and its pricing.\n"));

        CodeIndex *ci = app->codeIndex();
        QCOMPARE(ci->treeRootFor(work), work);
        QCOMPARE(ci->treeRootFor(shop + QStringLiteral("/src")), shop); // inside one, its own tree
        bool ok = false;
        const QString all = ci->runToolSync(work, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("formatMoney")}}, &ok);
        QVERIFY2(ok && all.contains(QStringLiteral("shop/src/format.cpp")) && all.contains(QStringLiteral("pricing/src/money.cpp")), qPrintable(all));
        const QString one = ci->runToolSync(work, QStringLiteral("code_search"),
                                            {{QStringLiteral("query"), QStringLiteral("formatMoney")}, {QStringLiteral("repos"), QJsonArray{QStringLiteral("pricing")}}}, &ok);
        QVERIFY2(ok && one.contains(QStringLiteral("pricing/src/money.cpp")) && !one.contains(QStringLiteral("shop/")), qPrintable(one));
        // a repository further down, by its folder's name
        const QString deep = ci->runToolSync(work, QStringLiteral("code_search"),
                                             {{QStringLiteral("query"), QStringLiteral("renderCart")}, {QStringLiteral("repos"), QJsonArray{QStringLiteral("web")}}}, &ok);
        QVERIFY2(ok && deep.contains(QStringLiteral("clients/web/web.ts")), qPrintable(deep));
        const QString unknown = ci->runToolSync(work, QStringLiteral("code_search"),
                                                {{QStringLiteral("query"), QStringLiteral("cart")}, {QStringLiteral("repos"), QJsonArray{QStringLiteral("nope")}}}, &ok);
        QVERIFY2(!ok && unknown.contains(QStringLiteral("No repository \"nope\"")) && unknown.contains(QStringLiteral("pricing")), qPrintable(unknown));
        QVERIFY(!ci->runToolSync(repo, QStringLiteral("code_search"),
                                 {{QStringLiteral("query"), QStringLiteral("total")}, {QStringLiteral("repos"), QJsonArray{QStringLiteral("billing")}}}, &ok)
                     .isEmpty());
        QVERIFY(!ok); // one repository: no repos to pick

        // references across repositories, and limited to some
        const QString refs = ci->runToolSync(work, QStringLiteral("find_references"), {{QStringLiteral("symbol"), QStringLiteral("priceWithTax")}}, &ok);
        QVERIFY2(ok && refs.contains(QStringLiteral("shop/src/cart.cpp")), qPrintable(refs));
        const QString refsIn = ci->runToolSync(work, QStringLiteral("find_references"),
                                               {{QStringLiteral("symbol"), QStringLiteral("priceWithTax")}, {QStringLiteral("repos"), QJsonArray{QStringLiteral("pricing")}}}, &ok);
        QVERIFY2(!refsIn.contains(QStringLiteral("shop/src/cart.cpp")), qPrintable(refsIn));

        // the maps name the repositories; one repository's map, a directory inside one
        const QString map = ci->runToolSync(work, QStringLiteral("code_map"), {}, &ok);
        QVERIFY2(ok && map.contains(QStringLiteral("A folder of 3 git repositories: clients/web, pricing, shop.")), qPrintable(map));
        const QString shopMap = ci->runToolSync(work, QStringLiteral("code_map"), {{QStringLiteral("path"), QStringLiteral("shop")}}, &ok);
        QVERIFY2(ok && shopMap.startsWith(QStringLiteral("shop — ")) && !shopMap.contains(QStringLiteral("pricing/")), qPrintable(shopMap));
        const QString src = ci->runToolSync(work, QStringLiteral("code_map"),
                                            {{QStringLiteral("path"), QStringLiteral("src")}, {QStringLiteral("repos"), QJsonArray{QStringLiteral("shop")}}}, &ok);
        QVERIFY2(ok && src.startsWith(QStringLiteral("shop/src/ — 2 files")) && src.contains(QStringLiteral("cart.cpp")), qPrintable(src));
        const QString orient = ci->orientation(work);
        QVERIFY2(orient.contains(QStringLiteral("A folder of 3 git repositories: clients/web, pricing, shop.")), qPrintable(orient));
        if (haveGit) { // each repository's .gitignore holds
            const QString ignored = ci->runToolSync(work, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("cartTotalCached")}}, &ok);
            QVERIFY2(!ignored.contains(QStringLiteral("generated/")), qPrintable(ignored));
        }

        // an agent working in the folder gets the tools
        Agent::Options o;
        o.engine = QStringLiteral("cmd");
        o.cwd = work;
        o.permissionMode = QStringLiteral("ask");
        Agent *a = app->spawn(o, /*start=*/false);
        QVERIFY(ci->enabledFor(a));
        app->removeAgent(a->id());
        QDir(work).removeRecursively();
    }

    // ---- manual look at a real tree: CODEINDEX_EVAL=<dir> [CODEINDEX_QUERIES="q1|q2"] ------------------
    void evalTree()
    {
        const QString dir = qEnvironmentVariable("CODEINDEX_EVAL");
        if (dir.isEmpty())
            QSKIP("set CODEINDEX_EVAL=<git work tree> to print the tools' answers for it");
        QElapsedTimer t;
        t.start();
        bool ok = false;
        QString out = app->codeIndex()->runToolSync(dir, QStringLiteral("code_map"), {}, &ok, 120000);
        {
            QVariantMap g = app->codeIndex()->graph(dir);
            waitFor([&] { g = app->codeIndex()->graph(dir); return g.value(QStringLiteral("indexed")).toBool() && !g.value(QStringLiteral("layingOut")).toBool(); }, 60000);
            const QVariantList gs = g.value(QStringLiteral("groups")).toList();
            int overlaps = 0;
            for (int a = 0; a < gs.size(); ++a)
                for (int b = a + 1; b < gs.size(); ++b) {
                    const QVariantMap A = gs.at(a).toMap(), B = gs.at(b).toMap();
                    const double d = std::hypot(A.value(QStringLiteral("x")).toDouble() - B.value(QStringLiteral("x")).toDouble(),
                                                A.value(QStringLiteral("y")).toDouble() - B.value(QStringLiteral("y")).toDouble());
                    if (d < A.value(QStringLiteral("r")).toDouble() + B.value(QStringLiteral("r")).toDouble())
                        ++overlaps;
                }
            qInfo() << "groups" << gs.size() << "overlapping pairs" << overlaps << "first" << gs.value(0);
        }
        qInfo().noquote() << "== code_map (" << t.elapsed() << "ms )\n" << out;
        const QStringList queries = qEnvironmentVariable("CODEINDEX_QUERIES", QStringLiteral("where are permission prompts answered|AI titles for agents")).split(QLatin1Char('|'));
        for (const QString &q : queries) {
            t.restart();
            out = app->codeIndex()->runToolSync(dir, QStringLiteral("code_search"), {{QStringLiteral("query"), q}}, &ok);
            qInfo().noquote() << "== code_search" << q << "(" << t.elapsed() << "ms )\n" << out;
        }
        for (const QString &sym : qEnvironmentVariable("CODEINDEX_SYMBOLS").split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
            out = app->codeIndex()->runToolSync(dir, QStringLiteral("find_references"), {{QStringLiteral("symbol"), sym}}, &ok);
            qInfo().noquote() << "== find_references" << sym << "\n" << out;
        }
        for (const QString &file : qEnvironmentVariable("CODEINDEX_FILES").split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
            out = app->codeIndex()->runToolSync(dir, QStringLiteral("file_outline"), {{QStringLiteral("path"), file}}, &ok);
            qInfo().noquote() << "== file_outline" << file << "\n" << out;
        }
        // CODEINDEX_MAPS="src/core|src/core/Agent.cpp|?permission prompts": code_map with a path, or a query after "?"
        for (const QString &m : qEnvironmentVariable("CODEINDEX_MAPS").split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
            const QJsonObject args = m.startsWith(QLatin1Char('?')) ? QJsonObject{{QStringLiteral("query"), m.mid(1)}} : QJsonObject{{QStringLiteral("path"), m}};
            t.restart();
            out = app->codeIndex()->runToolSync(dir, QStringLiteral("code_map"), args, &ok);
            qInfo().noquote() << "== code_map" << m << "(" << t.elapsed() << "ms )\n" << out;
        }
        qInfo().noquote() << "== orientation\n" << app->codeIndex()->orientation(dir);
    }
};

QTEST_MAIN(TestCodeIndex)
#include "tst_codeindex.moc"

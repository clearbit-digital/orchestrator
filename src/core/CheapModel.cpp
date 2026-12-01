#include "CheapModel.h"
#include "AppController.h"
#include "Boxes.h"
#include "ClaudeAccounts.h"

#include "AgentUtil.h"

#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>

namespace CheapModel {

bool supported(const QString &engine)
{
    return engine == QLatin1String("claude") || engine == QLatin1String("cmd");
}

QString defaultModel(const QString &engine)
{
    if (engine == QLatin1String("cmd"))
        return QStringLiteral("deepseek/deepseek-v4-flash");
    return QStringLiteral("haiku");
}

Result parse(const QString &engine, const QByteArray &out, const QByteArray &err, int exitCode)
{
    Result r;
    QJsonObject result;
    for (const QByteArray &line : out.split('\n')) {
        const QJsonObject o = QJsonDocument::fromJson(line.trimmed()).object();
        if (o.value(QStringLiteral("type")).toString() == QLatin1String("result"))
            result = o;
    }
    if (result.isEmpty()) {
        r.error = QString::fromUtf8(err).trimmed().left(400);
        if (r.error.isEmpty())
            r.error = exitCode == 0 ? QStringLiteral("no answer") : QStringLiteral("exited with code %1").arg(exitCode);
        r.limited = AgentUtil::isUsageLimitError(r.error);
        return r;
    }
    if (engine == QLatin1String("cmd")) {
        const QJsonObject u = result.value(QStringLiteral("usage")).toObject();
        r.inputTokens = u.value(QStringLiteral("inputTokens")).toInteger() + u.value(QStringLiteral("cacheReadTokens")).toInteger()
                        + u.value(QStringLiteral("cacheWriteTokens")).toInteger();
        r.outputTokens = u.value(QStringLiteral("outputTokens")).toInteger();
        r.text = result.value(QStringLiteral("finalText")).toString();
        const bool failed = result.value(QStringLiteral("subtype")).toString() == QLatin1String("error");
        if (failed || r.text.trimmed().isEmpty()) {
            r.error = result.value(QStringLiteral("error")).toString().trimmed();
            if (r.error.isEmpty())
                r.error = QStringLiteral("empty answer");
            r.limited = AgentUtil::isUsageLimitError(r.error);
            return r;
        }
    } else {
        const QJsonObject u = result.value(QStringLiteral("usage")).toObject();
        r.inputTokens = u.value(QStringLiteral("input_tokens")).toInteger() + u.value(QStringLiteral("cache_read_input_tokens")).toInteger()
                        + u.value(QStringLiteral("cache_creation_input_tokens")).toInteger();
        r.outputTokens = u.value(QStringLiteral("output_tokens")).toInteger();
        r.costUsd = result.value(QStringLiteral("total_cost_usd")).toDouble();
        r.text = result.value(QStringLiteral("result")).toString();
        if (result.value(QStringLiteral("is_error")).toBool() || r.text.trimmed().isEmpty()) {
            r.error = r.text.trimmed().isEmpty() ? result.value(QStringLiteral("subtype")).toString() : r.text.trimmed().left(400);
            r.text.clear();
            r.limited = AgentUtil::isUsageLimitError(r.error);
            return r;
        }
    }
    r.ok = true;
    return r;
}

void run(QObject *context, const QString &engine, const QString &programIn, const QString &model, const QString &system,
         const QString &prompt, int timeoutMs, Callback done, const QString &box)
{
    const QString stub = qEnvironmentVariable("ORCH_CHEAP_MODEL_PROGRAM");
    const QString program = stub.isEmpty() ? programIn : stub;
    Boxes *boxes = AppController::instance() ? AppController::instance()->boxes() : nullptr;
    const bool inBox = stub.isEmpty() && boxes && boxes->enabled();
    auto failSoon = [context, done](const QString &error) {
        Result r;
        r.error = error;
        QTimer::singleShot(0, context, [done, r] { done(r); });
    };
    if (inBox && (box.isEmpty() || engine != QLatin1String("claude"))) {
        failSoon(box.isEmpty() ? QStringLiteral("the project has no basebox box (with basebox nothing runs on the host)")
                               : QStringLiteral("only Claude Code runs in basebox boxes"));
        return;
    }
    if (!supported(engine) || (!inBox && program.isEmpty())) {
        failSoon(QStringLiteral("%1 isn't available for one-shot prompts").arg(engine.isEmpty() ? QStringLiteral("(no engine)") : engine));
        return;
    }
    const QString m = model.isEmpty() ? defaultModel(engine) : model;
    QStringList args;
    QString input = prompt;
    if (engine == QLatin1String("cmd")) {
        args = {QStringLiteral("-p"), QStringLiteral("--no-session"), QStringLiteral("--model"), m, QStringLiteral("--output-format"),
                QStringLiteral("json"), QStringLiteral("--skip-onboarding"), QStringLiteral("--no-auto-update"), QStringLiteral("--max-turns"),
                QStringLiteral("1"), QStringLiteral("--no-skills")};
        if (!system.isEmpty())
            input = system + QStringLiteral("\n\n") + prompt; // no system-prompt flag: it heads the prompt
    } else {
        args = {QStringLiteral("-p"), QStringLiteral("--model"), m, QStringLiteral("--no-session-persistence"), QStringLiteral("--output-format"),
                QStringLiteral("json"), QStringLiteral("--tools"), QString(), QStringLiteral("--max-turns"), QStringLiteral("1"),
                QStringLiteral("--setting-sources"), QString(), QStringLiteral("--strict-mcp-config"), QStringLiteral("--disable-slash-commands")};
        if (!system.isEmpty())
            args << QStringLiteral("--system-prompt") << system;
    }
    if (!stub.isEmpty())
        args.prepend(engine); // the stub learns which engine it stands in for

    auto *p = new QProcess(context);
    QProcessEnvironment env = AgentUtil::agentEnvironment();
    if (engine != QLatin1String("cmd") && AppController::instance())
        AppController::instance()->claudeAccounts()->applyActive(env); // the Claude account in use
    p->setProcessEnvironment(env);
    p->setWorkingDirectory(AgentUtil::runtimeDir()); // no project instructions to load
    QString launchProgram = program;
    if (inBox) {
        Boxes::Launch l;
        QString err;
        if (!boxes->claudeOneShot(box, args, &l, &err)) {
            delete p;
            failSoon(QStringLiteral("box %1: %2").arg(box, err));
            return;
        }
        launchProgram = l.program;
        args = l.arguments;
        p->setProcessEnvironment(l.environment);
        p->setWorkingDirectory(QDir::homePath());
    }
    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    auto finished = std::make_shared<bool>(false);
    auto finish = [p, done, finished, timer](Result r) {
        if (*finished)
            return;
        *finished = true;
        r.ms = timer->elapsed();
        p->deleteLater();
        done(r);
    };
    QObject::connect(p, &QProcess::finished, p, [p, engine, finish](int code, QProcess::ExitStatus) {
        finish(parse(engine, p->readAllStandardOutput(), p->readAllStandardError(), code));
    });
    QObject::connect(p, &QProcess::errorOccurred, p, [p, finish](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        Result r;
        r.error = QStringLiteral("couldn't start %1").arg(p->program());
        finish(r);
    });
    QTimer::singleShot(timeoutMs, p, [p, finish] {
        if (p->state() == QProcess::NotRunning)
            return;
        Result r;
        r.error = QStringLiteral("timed out");
        finish(r); // first, so the kill's own "finished" doesn't report an exit code instead
        p->kill();
        p->waitForFinished(2000);
    });
    p->start(launchProgram, args);
    p->write(input.toUtf8());
    p->closeWriteChannel();
}

} // namespace CheapModel

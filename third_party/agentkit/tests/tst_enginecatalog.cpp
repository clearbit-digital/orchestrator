#include "EngineCatalog.h"

#include <QTemporaryDir>
#include <QtTest>

class TestEngineCatalog : public QObject
{
    Q_OBJECT
private slots:
    void ollamaUrlFollowsOllamaHost()
    {
        qunsetenv("OLLAMA_HOST");
        QCOMPARE(EngineCatalog::ollamaUrl(), QStringLiteral("http://127.0.0.1:11434"));
        qputenv("OLLAMA_HOST", "0.0.0.0");
        QCOMPARE(EngineCatalog::ollamaUrl(), QStringLiteral("http://127.0.0.1:11434"));
        qputenv("OLLAMA_HOST", "gpu-box:8080");
        QCOMPARE(EngineCatalog::ollamaUrl(), QStringLiteral("http://gpu-box:8080"));
        qputenv("OLLAMA_HOST", "https://ollama.example.com/");
        QCOMPARE(EngineCatalog::ollamaUrl(), QStringLiteral("https://ollama.example.com"));
        qunsetenv("OLLAMA_HOST");
    }

    void ollamaModelsAreThePulledOnes()
    {
        QTemporaryDir dir;
        const auto pull = [&](const QString &path) {
            QVERIFY(QDir().mkpath(QFileInfo(dir.filePath(QStringLiteral("manifests/") + path)).path()));
            QFile f(dir.filePath(QStringLiteral("manifests/") + path));
            QVERIFY(f.open(QIODevice::WriteOnly));
        };
        pull(QStringLiteral("registry.ollama.ai/library/qwen3-coder/30b"));
        pull(QStringLiteral("registry.ollama.ai/library/gpt-oss/20b"));
        pull(QStringLiteral("registry.ollama.ai/someone/tiny/latest"));
        pull(QStringLiteral("hf.co/org/model-GGUF/Q4_K_M"));
        qputenv("OLLAMA_MODELS", dir.path().toUtf8());
        QCOMPARE(EngineCatalog::ollamaModels(), (QStringList{QStringLiteral("gpt-oss:20b"), QStringLiteral("hf.co/org/model-GGUF:Q4_K_M"),
                                                             QStringLiteral("qwen3-coder:30b"), QStringLiteral("someone/tiny:latest")}));
        QCOMPARE(EngineCatalog::models(QStringLiteral("ollama")).value(0), QString());
        QCOMPARE(EngineCatalog::models(QStringLiteral("ollama")).size(), 5);
        qunsetenv("OLLAMA_MODELS");
    }

    void mlxUrlFollowsMlxServeUrl()
    {
        qunsetenv("MLX_SERVE_URL");
        QCOMPARE(EngineCatalog::mlxUrl(), QStringLiteral("http://127.0.0.1:11234"));
        qputenv("MLX_SERVE_URL", "0.0.0.0:9000");
        QCOMPARE(EngineCatalog::mlxUrl(), QStringLiteral("http://127.0.0.1:9000"));
        qputenv("MLX_SERVE_URL", "https://mac.example.com/");
        QCOMPARE(EngineCatalog::mlxUrl(), QStringLiteral("https://mac.example.com"));
        qunsetenv("MLX_SERVE_URL");
    }

    void mlxIsPiOnTheServer()
    {
        QVERIFY(EngineCatalog::engines().contains(QStringLiteral("mlx")));
        QVERIFY(EngineCatalog::supported(QStringLiteral("mlx")));
        QCOMPARE(EngineCatalog::programName(QStringLiteral("mlx")), QStringLiteral("pi"));
        QVERIFY(!EngineCatalog::isClaudeCode(QStringLiteral("mlx")));
        QVERIFY(EngineCatalog::effortLevels(QStringLiteral("mlx"), QStringLiteral("any")).isEmpty());
    }

    void mlxHasNoModelsWhenTheServerIsDown()
    {
        qputenv("MLX_SERVE_URL", "127.0.0.1:1"); // nothing listens
        QVERIFY(EngineCatalog::mlxModels().isEmpty());
        QVERIFY(EngineCatalog::notFoundText(QStringLiteral("mlx")).contains(QLatin1String("MLX-Serve")));
        qunsetenv("MLX_SERVE_URL");
    }

    void ollamaIsPiUnderneath()
    {
        QVERIFY(EngineCatalog::engines().contains(QStringLiteral("ollama")));
        QVERIFY(EngineCatalog::supported(QStringLiteral("ollama")));
        QCOMPARE(EngineCatalog::programName(QStringLiteral("ollama")), QStringLiteral("pi"));
        QCOMPARE(EngineCatalog::permissionModes(QStringLiteral("ollama")), EngineCatalog::permissionModes(QStringLiteral("pi")));
        QVERIFY(EngineCatalog::effortLevels(QStringLiteral("ollama"), QStringLiteral("gpt-oss:20b")).isEmpty());
    }
};

QTEST_MAIN(TestEngineCatalog)
#include "tst_enginecatalog.moc"

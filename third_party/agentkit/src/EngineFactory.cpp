#include "ClaudeSession.h"
#include "PiSession.h"

#include <QJsonArray>
#include <QJsonObject>
#include "EngineCatalog.h"

EngineSession *EngineSession::create(const QString &engine, const EngineOptions &options, QObject *parent)
{
    if (engine == QLatin1String("pi"))
        return new PiSession(options, parent);
    if (engine == QLatin1String("claude"))
        return new ClaudeSession(options, parent);
    if (engine == QLatin1String("ollama")) {
        // Pi on Ollama's OpenAI-compatible API (its first pulled model unless one is chosen).
        EngineOptions o = options;
        if (o.model.isEmpty())
            o.model = EngineCatalog::ollamaModels().value(0);
        return new PiSession(o, parent,
                             {{"name", "ollama"}, {"baseUrl", EngineCatalog::ollamaUrl() + QStringLiteral("/v1")}, {"apiKey", "ollama"},
                              {"models", QJsonArray{QJsonObject{{"id", o.model}, {"contextWindow", 32768}}}}},
                             QStringLiteral("ollama"));
    }
    if (engine == QLatin1String("mlx")) {
        // The same on MLX-Serve's OpenAI-compatible API (its loaded model unless one is chosen).
        EngineOptions o = options;
        if (o.model.isEmpty())
            o.model = EngineCatalog::mlxModels().value(0);
        const int window = EngineCatalog::mlxContextWindow(o.model);
        return new PiSession(o, parent,
                             {{"name", "mlx"}, {"baseUrl", EngineCatalog::mlxUrl() + QStringLiteral("/v1")}, {"apiKey", "mlx-serve"},
                              {"models", QJsonArray{QJsonObject{{"id", o.model}, {"contextWindow", window > 0 ? window : 32768}}}}},
                             QStringLiteral("mlx"));
    }
    return nullptr;
}

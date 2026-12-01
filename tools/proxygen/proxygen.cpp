// orch-proxygen: generates the UI's proxy classes for the server's QML-facing core classes.
//
//   orch-proxygen <core metatypes.json> <config.json> <out dir>
//
// Input is moc's JSON for the core library (qt_extract_metatypes). Every class with a QML.Element
// class info gets a proxy of the same name, QML registration and API (properties, invokables,
// signals). The proxies keep a mirror of the server object (RemoteBase), so property reads are
// local; invokables are forwarded (void = fire and forget, else a blocking round trip) unless the
// config lists them as "local" (implemented by hand in src/client/LocalImpl.cpp from the mirror).
//
// Outputs: RemoteTypes.h / RemoteTypes.cpp (client) and RemoteProtocol.h (client and server: the
// interface hash both ends compare, and the exposed class list).
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cstdio>

namespace {

struct Arg {
    QString type, name;
};
struct Method {
    int index = 0;
    QString name, ret;
    QList<Arg> args;
    bool local = false;
    bool cached = false;
};
struct Prop {
    int index = 0;
    QString name, type, read, write, notify;
    bool constant = false;
    bool localWrite = false;
};
struct Class {
    QString name;
    QString base; // QObject | QAbstractListModel
    bool model = false, lazy = false, singleton = false;
    QList<QPair<QString, QString>> classInfos;
    QList<Prop> props;
    QList<Method> methods; // invokables and public slots
    QList<Method> signals_;
};

QHash<QString, Class> g_classes;
QStringList g_order;

[[noreturn]] void die(const QString &msg)
{
    std::fprintf(stderr, "orch-proxygen: %s\n", qPrintable(msg));
    std::exit(1);
}

QString bare(QString t)
{
    t = t.trimmed();
    if (t.endsWith(QLatin1Char('*')))
        t.chop(1);
    return t.trimmed();
}

bool isPointer(const QString &t) { return t.trimmed().endsWith(QLatin1Char('*')); }
bool isExposedPtr(const QString &t) { return isPointer(t) && g_classes.contains(bare(t)); }
bool isPrimitive(const QString &t)
{
    static const QSet<QString> p = {QStringLiteral("bool"), QStringLiteral("int"), QStringLiteral("double"),
                                    QStringLiteral("qint64"), QStringLiteral("quint64"), QStringLiteral("uint"),
                                    QStringLiteral("qreal"), QStringLiteral("float")};
    return p.contains(t.trimmed());
}

QString paramDecl(const Arg &a, int i)
{
    const QString n = a.name.isEmpty() ? QStringLiteral("a%1").arg(i) : a.name;
    if (isPointer(a.type))
        return bare(a.type) + QStringLiteral(" *") + n;
    if (isPrimitive(a.type))
        return a.type + QLatin1Char(' ') + n;
    return QStringLiteral("const ") + a.type + QStringLiteral(" &") + n;
}

QString argName(const Arg &a, int i) { return a.name.isEmpty() ? QStringLiteral("a%1").arg(i) : a.name; }

// C++ value -> QVariant for the wire
QString toWire(const QString &type, const QString &expr)
{
    if (isPointer(type))
        return QStringLiteral("QVariant::fromValue<QObject *>(%1)").arg(expr);
    if (type == QLatin1String("QJSValue"))
        return QStringLiteral("remoteCallbackArg(%1)").arg(expr);
    if (type == QLatin1String("QVariant"))
        return expr;
    return QStringLiteral("QVariant::fromValue(%1)").arg(expr);
}

// QVariant from the wire -> C++ value
QString fromWire(const QString &type, const QString &expr)
{
    if (isPointer(type))
        return QStringLiteral("qobject_cast<%1 *>(%2.value<QObject *>())").arg(bare(type), expr);
    if (type == QLatin1String("QList<QObject*>") || type == QLatin1String("QList<QObject *>"))
        return QStringLiteral("Remote::objectList(%1)").arg(expr);
    if (type == QLatin1String("QVariant"))
        return expr;
    return QStringLiteral("%1.value<%2>()").arg(expr, type);
}

QString cppType(const QString &t)
{
    if (isPointer(t))
        return bare(t) + QStringLiteral(" *");
    if (t == QLatin1String("QList<QObject*>"))
        return QStringLiteral("QList<QObject *>");
    return t;
}

QString cstr(const QString &s)
{
    QString o = s;
    o.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + o + QLatin1Char('"');
}

QList<Method> readMethods(const QJsonArray &arr, bool publicOnly, const QSet<QString> &local, const QSet<QString> &cached = {})
{
    QList<Method> out;
    for (const QJsonValue &v : arr) {
        const QJsonObject m = v.toObject();
        if (publicOnly && m.value(QStringLiteral("access")).toString() != QLatin1String("public"))
            continue;
        Method x;
        x.index = m.value(QStringLiteral("index")).toInt();
        x.name = m.value(QStringLiteral("name")).toString();
        x.ret = m.value(QStringLiteral("returnType")).toString();
        for (const QJsonValue &a : m.value(QStringLiteral("arguments")).toArray())
            x.args.append({a.toObject().value(QStringLiteral("type")).toString(), a.toObject().value(QStringLiteral("name")).toString()});
        x.local = local.contains(x.name);
        x.cached = cached.contains(x.name);
        out.append(x);
    }
    return out;
}

void load(const QString &metatypes, const QJsonObject &config)
{
    QFile f(metatypes);
    if (!f.open(QIODevice::ReadOnly))
        die(QStringLiteral("cannot read %1").arg(metatypes));
    const QJsonArray files = QJsonDocument::fromJson(f.readAll()).array();
    const QJsonObject localCfg = config.value(QStringLiteral("local")).toObject();
    const QJsonObject writeCfg = config.value(QStringLiteral("localWrite")).toObject();
    const QJsonObject cachedCfg = config.value(QStringLiteral("cached")).toObject();
    QSet<QString> lazy;
    for (const QJsonValue &v : config.value(QStringLiteral("lazyModels")).toArray())
        lazy.insert(v.toString());

    QList<QJsonObject> found;
    for (const QJsonValue &fv : files) {
        for (const QJsonValue &cv : fv.toObject().value(QStringLiteral("classes")).toArray()) {
            const QJsonObject c = cv.toObject();
            bool qml = false;
            for (const QJsonValue &ci : c.value(QStringLiteral("classInfos")).toArray())
                qml |= ci.toObject().value(QStringLiteral("name")).toString() == QLatin1String("QML.Element");
            if (qml && c.value(QStringLiteral("object")).toBool())
                found.append(c);
        }
    }
    // names first: types refer to each other
    for (const QJsonObject &c : found)
        g_classes.insert(c.value(QStringLiteral("className")).toString(), Class{});
    for (const QJsonObject &c : found) {
        Class k;
        k.name = c.value(QStringLiteral("className")).toString();
        const QJsonArray supers = c.value(QStringLiteral("superClasses")).toArray();
        k.base = supers.isEmpty() ? QStringLiteral("QObject") : supers.first().toObject().value(QStringLiteral("name")).toString();
        if (k.base == QLatin1String("QAbstractListModel"))
            k.model = true;
        else if (k.base != QLatin1String("QObject"))
            die(QStringLiteral("%1: unsupported base class %2").arg(k.name, k.base));
        k.lazy = lazy.contains(k.name);
        for (const QJsonValue &ci : c.value(QStringLiteral("classInfos")).toArray()) {
            const QJsonObject o = ci.toObject();
            k.classInfos.append({o.value(QStringLiteral("name")).toString(), o.value(QStringLiteral("value")).toString()});
            if (o.value(QStringLiteral("name")).toString() == QLatin1String("QML.Singleton"))
                k.singleton = true;
        }
        QSet<QString> local, localWrite, cached;
        for (const QJsonValue &v : localCfg.value(k.name).toArray())
            local.insert(v.toString());
        for (const QJsonValue &v : cachedCfg.value(k.name).toArray())
            cached.insert(v.toString());
        for (const QJsonValue &v : writeCfg.value(k.name).toArray())
            localWrite.insert(v.toString());
        for (const QJsonValue &pv : c.value(QStringLiteral("properties")).toArray()) {
            const QJsonObject p = pv.toObject();
            Prop x;
            x.index = p.value(QStringLiteral("index")).toInt();
            x.name = p.value(QStringLiteral("name")).toString();
            x.type = p.value(QStringLiteral("type")).toString();
            x.read = p.value(QStringLiteral("read")).toString();
            x.write = p.value(QStringLiteral("write")).toString();
            x.notify = p.value(QStringLiteral("notify")).toString();
            x.constant = p.value(QStringLiteral("constant")).toBool();
            x.localWrite = localWrite.contains(x.name);
            if (x.read.isEmpty())
                die(QStringLiteral("%1::%2: MEMBER properties are not supported").arg(k.name, x.name));
            k.props.append(x);
        }
        k.signals_ = readMethods(c.value(QStringLiteral("signals")).toArray(), false, {});
        k.methods = readMethods(c.value(QStringLiteral("slots")).toArray(), true, local, cached)
                  + readMethods(c.value(QStringLiteral("methods")).toArray(), true, local, cached);
        for (const QString &l : local + cached) {
            if (std::none_of(k.methods.cbegin(), k.methods.cend(), [&](const Method &m) { return m.name == l && (!m.cached || m.ret != QLatin1String("void")); }))
                die(QStringLiteral("config: %1::%2 is not an invokable (that returns something)").arg(k.name, l));
        }
        g_classes[k.name] = k;
        g_order.append(k.name);
    }
    std::sort(g_order.begin(), g_order.end());
    if (g_order.isEmpty())
        die(QStringLiteral("no QML classes in %1").arg(metatypes));
}

int signalIndex(const Class &k, const QString &name)
{
    for (const Method &s : k.signals_)
        if (s.name == name)
            return s.index;
    return -1;
}

QString interfaceText()
{
    QString t;
    for (const QString &n : std::as_const(g_order)) {
        const Class &k = g_classes[n];
        t += QStringLiteral("class %1 : %2%3\n").arg(k.name, k.base, k.lazy ? QStringLiteral(" lazy") : QString());
        for (const Prop &p : k.props)
            t += QStringLiteral(" p%1 %2 %3 %4 %5 %6\n").arg(p.index).arg(p.type, p.name, p.write, p.notify).arg(p.constant);
        for (const Method &m : k.signals_) {
            t += QStringLiteral(" s%1 %2(").arg(m.index).arg(m.name);
            for (const Arg &a : m.args) t += a.type + QLatin1Char(',');
            t += QStringLiteral(")\n");
        }
        for (const Method &m : k.methods) {
            t += QStringLiteral(" m%1 %2 %3(").arg(m.index).arg(m.ret, m.name);
            for (const Arg &a : m.args) t += a.type + QLatin1Char(',');
            t += QStringLiteral(")\n");
        }
    }
    return t;
}

QString methodSig(const Class &k, const Method &m, bool qualified)
{
    QStringList params;
    for (int i = 0; i < m.args.size(); ++i)
        params << paramDecl(m.args.at(i), i);
    return QStringLiteral("%1 %2%3(%4) const").arg(cppType(m.ret), qualified ? k.name + QStringLiteral("::") : QString(), m.name, params.join(QStringLiteral(", ")));
}

QString genHeader()
{
    QString h;
    h += QStringLiteral("// Generated by orch-proxygen from the core classes' moc data. Do not edit.\n#pragma once\n\n"
                        "#include \"RemoteBase.h\"\n\n#include <QDateTime>\n#include <QJSValue>\n#include <QStringList>\n"
                        "#include <QVariantList>\n#include <QVariantMap>\n#include <QtQml/qqmlregistration.h>\n\n"
                        "class QQmlEngine;\nclass QJSEngine;\n\n");
    for (const QString &n : std::as_const(g_order))
        h += QStringLiteral("class %1;\n").arg(n);
    h += QLatin1Char('\n');
    for (const QString &n : std::as_const(g_order)) {
        const Class &k = g_classes[n];
        const QString base = k.model ? QStringLiteral("RemoteListModel") : QStringLiteral("RemoteObject");
        h += QStringLiteral("class %1 : public %2\n{\n    Q_OBJECT\n").arg(k.name, base);
        QString element, uncreatable;
        bool creatableFalse = false;
        for (const auto &ci : k.classInfos) {
            if (ci.first == QLatin1String("QML.Element"))
                element = ci.second;
            else if (ci.first == QLatin1String("QML.UncreatableReason"))
                uncreatable = ci.second;
            else if (ci.first == QLatin1String("QML.Creatable"))
                creatableFalse = ci.second == QLatin1String("false");
        }
        h += element == QLatin1String("auto") ? QStringLiteral("    QML_ELEMENT\n") : QStringLiteral("    QML_NAMED_ELEMENT(%1)\n").arg(element);
        if (k.singleton)
            h += QStringLiteral("    QML_SINGLETON\n");
        else if (creatableFalse || !uncreatable.isEmpty())
            h += QStringLiteral("    QML_UNCREATABLE(%1)\n").arg(cstr(uncreatable.isEmpty() ? QStringLiteral("Owned by the server") : uncreatable));
        for (const Prop &p : k.props) {
            h += QStringLiteral("    Q_PROPERTY(%1 %2 READ %3").arg(cppType(p.type), p.name, p.read);
            if (!p.write.isEmpty())
                h += QStringLiteral(" WRITE %1").arg(p.write);
            if (p.constant)
                h += QStringLiteral(" CONSTANT");
            else if (!p.notify.isEmpty())
                h += QStringLiteral(" NOTIFY %1").arg(p.notify);
            h += QStringLiteral(")\n");
        }
        h += QStringLiteral("\npublic:\n    explicit %1(RemoteClient *client, const QString &remoteId);\n").arg(k.name);
        h += QStringLiteral("    static const RemoteClass &remoteClassInfo();\n    const RemoteClass &remoteClass() const override { return remoteClassInfo(); }\n");
        if (k.singleton)
            h += QStringLiteral("    static %1 *create(QQmlEngine *, QJSEngine *);\n").arg(k.name);
        h += QLatin1Char('\n');
        for (const Prop &p : k.props) {
            h += QStringLiteral("    %1 %2() const;\n").arg(cppType(p.type), p.read);
            if (!p.write.isEmpty())
                h += QStringLiteral("    void %1(%2);\n").arg(p.write, paramDecl({p.type, QStringLiteral("value")}, 0));
        }
        h += QLatin1Char('\n');
        for (const Method &m : k.methods)
            h += QStringLiteral("    Q_INVOKABLE %1;\n").arg(methodSig(k, m, false));
        h += QStringLiteral("\nsignals:\n");
        for (const Method &s : k.signals_) {
            QStringList params;
            for (int i = 0; i < s.args.size(); ++i)
                params << paramDecl(s.args.at(i), i);
            h += QStringLiteral("    void %1(%2);\n").arg(s.name, params.join(QStringLiteral(", ")));
        }
        h += QStringLiteral("\nprotected:\n    void remoteEmit(int signalIndex, const QVariantList &args) override;\n};\n\n");
    }
    h += QStringLiteral("namespace Remote {\n// Proxy for a server class (nullptr if unknown).\nRemoteBase *createProxy(const QByteArray &className, RemoteClient *client, const QString &remoteId);\n}\n");
    return h;
}

QString genSource()
{
    QString s;
    s += QStringLiteral("// Generated by orch-proxygen. Do not edit.\n#include \"RemoteTypes.h\"\n#include \"RemoteClient.h\"\n\n");
    for (const QString &n : std::as_const(g_order)) {
        const Class &k = g_classes[n];
        const QString base = k.model ? QStringLiteral("RemoteListModel") : QStringLiteral("RemoteObject");
        // class description: property names / notify signals (by index), lazy flag
        s += QStringLiteral("const RemoteClass &%1::remoteClassInfo()\n{\n    static const RemoteClass c{%2, %3, %4, {\n")
                 .arg(k.name, cstr(k.name), k.model ? QStringLiteral("true") : QStringLiteral("false"), k.lazy ? QStringLiteral("true") : QStringLiteral("false"));
        int countProp = -1;
        for (const Prop &p : k.props) {
            s += QStringLiteral("        {%1, %2, %3},\n").arg(cstr(p.name)).arg(p.constant ? -1 : signalIndex(k, p.notify)).arg(p.constant ? QStringLiteral("true") : QStringLiteral("false"));
            if (k.model && p.name == QLatin1String("count"))
                countProp = p.index;
        }
        s += QStringLiteral("    }, %1};\n    return c;\n}\n\n").arg(countProp);
        s += QStringLiteral("%1::%1(RemoteClient *client, const QString &remoteId)\n    : %2(client, remoteId, %3)\n{\n}\n\n")
                 .arg(k.name, base).arg(k.props.size());
        if (k.singleton)
            s += QStringLiteral("%1 *%1::create(QQmlEngine *, QJSEngine *)\n{\n    return Remote::singleton<%1>();\n}\n\n").arg(k.name);
        for (const Prop &p : k.props) {
            if (k.model && p.name == QLatin1String("count"))
                s += QStringLiteral("%1 %2::%3() const\n{\n    return rowCount();\n}\n\n").arg(cppType(p.type), k.name, p.read);
            else
                s += QStringLiteral("%1 %2::%3() const\n{\n    return %4;\n}\n\n").arg(cppType(p.type), k.name, p.read, fromWire(p.type, QStringLiteral("remoteProp(%1)").arg(p.index)));
            if (!p.write.isEmpty() && !p.localWrite)
                s += QStringLiteral("void %1::%2(%3)\n{\n    remoteWrite(%4, %5);\n}\n\n")
                         .arg(k.name, p.write, paramDecl({p.type, QStringLiteral("value")}, 0)).arg(p.index).arg(toWire(p.type, QStringLiteral("value")));
        }
        for (const Method &m : k.methods) {
            if (m.local)
                continue; // LocalImpl.cpp
            QStringList wire;
            for (int i = 0; i < m.args.size(); ++i)
                wire << toWire(m.args.at(i).type, argName(m.args.at(i), i));
            const QString mode = m.ret == QLatin1String("void") ? QStringLiteral("RemoteBase::Send")
                               : m.cached                   ? QStringLiteral("RemoteBase::AskCached")
                                                            : QStringLiteral("RemoteBase::Ask");
            const QString call = QStringLiteral("remoteCall(%1, {%2}, %3)").arg(m.index).arg(wire.join(QStringLiteral(", ")), mode);
            if (m.ret == QLatin1String("void"))
                s += QStringLiteral("%1\n{\n    %2;\n}\n\n").arg(methodSig(k, m, true), call);
            else
                s += QStringLiteral("%1\n{\n    return %2;\n}\n\n").arg(methodSig(k, m, true), fromWire(m.ret, call));
        }
        s += QStringLiteral("void %1::remoteEmit(int signalIndex, const QVariantList &args)\n{\n    Q_UNUSED(args);\n    switch (signalIndex) {\n").arg(k.name);
        for (const Method &sg : k.signals_) {
            QStringList a;
            for (int i = 0; i < sg.args.size(); ++i)
                a << fromWire(sg.args.at(i).type, QStringLiteral("args.value(%1)").arg(i));
            s += QStringLiteral("    case %1: emit %2(%3); break;\n").arg(sg.index).arg(sg.name, a.join(QStringLiteral(", ")));
        }
        s += QStringLiteral("    default: break;\n    }\n}\n\n");
        Q_UNUSED(base);
    }
    s += QStringLiteral("RemoteBase *Remote::createProxy(const QByteArray &className, RemoteClient *client, const QString &remoteId)\n{\n");
    for (const QString &n : std::as_const(g_order))
        s += QStringLiteral("    if (className == %1)\n        return new %2(client, remoteId);\n").arg(cstr(n), n);
    s += QStringLiteral("    return nullptr;\n}\n");
    return s;
}

QString genProtocol(const QString &hash)
{
    QString h = QStringLiteral("// Generated by orch-proxygen. Do not edit.\n#pragma once\n\nnamespace RemoteProtocol {\n"
                               "// Changes whenever the QML-facing interface of the core classes does: client and server must match.\n");
    h += QStringLiteral("inline constexpr const char kHash[] = \"%1\";\n").arg(hash);
    h += QStringLiteral("// Classes served to the UI; the server mirrors these (and only these) to its clients.\ninline constexpr const char *kClasses[] = {");
    QStringList names, lazy;
    for (const QString &n : std::as_const(g_order)) {
        names << cstr(n);
        if (g_classes[n].lazy)
            lazy << cstr(n);
    }
    h += names.join(QStringLiteral(", ")) + QStringLiteral("};\n");
    h += QStringLiteral("// Models whose rows are only sent to a client that subscribes (big ones: transcripts).\ninline constexpr const char *kLazyModels[] = {");
    h += lazy.join(QStringLiteral(", ")) + QStringLiteral("};\n} // namespace RemoteProtocol\n");
    return h;
}

void write(const QString &path, const QString &text)
{
    // leave unchanged files alone: no rebuild of everything that includes them
    QFile old(path);
    if (old.open(QIODevice::ReadOnly) && old.readAll() == text.toUtf8())
        return;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        die(QStringLiteral("cannot write %1").arg(path));
    f.write(text.toUtf8());
    if (!f.commit())
        die(QStringLiteral("cannot write %1").arg(path));
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() != 4)
        die(QStringLiteral("usage: orch-proxygen <metatypes.json> <config.json> <outdir>"));
    QFile cf(args.at(2));
    if (!cf.open(QIODevice::ReadOnly))
        die(QStringLiteral("cannot read %1").arg(args.at(2)));
    QJsonParseError err;
    const QJsonObject config = QJsonDocument::fromJson(cf.readAll(), &err).object();
    if (err.error != QJsonParseError::NoError)
        die(QStringLiteral("%1: %2").arg(args.at(2), err.errorString()));
    load(args.at(1), config);
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(interfaceText().toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    QDir().mkpath(args.at(3));
    const QDir out(args.at(3));
    write(out.filePath(QStringLiteral("RemoteTypes.h")), genHeader());
    write(out.filePath(QStringLiteral("RemoteTypes.cpp")), genSource());
    write(out.filePath(QStringLiteral("RemoteProtocol.h")), genProtocol(hash));
    // the build's OUTPUT (the files above are byproducts, only touched when they change)
    QFile stamp(out.filePath(QStringLiteral("proxygen.stamp")));
    if (!stamp.open(QIODevice::WriteOnly | QIODevice::Truncate))
        die(QStringLiteral("cannot write the stamp file"));
    stamp.write(hash.toLatin1() + '\n');
    return 0;
}

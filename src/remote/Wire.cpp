#include "Wire.h"

#include <QIODevice>
#include "../core/Hashing.h" // header-only: also built into the phone app, which has no src/core on its include path
#include <QtEndian>

namespace Wire {

QDataStream &operator<<(QDataStream &s, const Ref &r) { return s << r.id << r.cls; }
QDataStream &operator>>(QDataStream &s, Ref &r) { return s >> r.id >> r.cls; }
QDataStream &operator<<(QDataStream &s, const CallbackRef &r) { return s << r.id; }
QDataStream &operator>>(QDataStream &s, CallbackRef &r) { return s >> r.id; }
QDataStream &operator<<(QDataStream &s, const TextAppend &r) { return s << r.suffix; }
QDataStream &operator>>(QDataStream &s, TextAppend &r) { return s >> r.suffix; }

void registerTypes()
{
    qRegisterMetaType<Ref>("Wire::Ref");
    qRegisterMetaType<CallbackRef>("Wire::CallbackRef");
    qRegisterMetaType<TextAppend>("Wire::TextAppend");
}

QString normalizeCode(const QString &code)
{
    QString out;
    for (const QChar c : code)
        if (c.isLetterOrNumber())
            out.append(c.toUpper());
    return out;
}

QByteArray authProof(const QString &code, const QByteArray &nonce)
{
    return hashing::hmacSha256(nonce, normalizeCode(code).toUtf8()).toHex();
}

bool sameBytes(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    return diff == 0;
}

Out::Out(Msg type)
    : m_buf(4, '\0')
    , m_stream(&m_buf, QIODevice::WriteOnly | QIODevice::Append)
{
    m_stream.setVersion(QDataStream::Qt_6_8);
    m_stream << quint8(type);
}

QByteArray Out::frame() const
{
    QByteArray f = m_buf;
    qToBigEndian(quint32(f.size() - 4), f.data());
    return f;
}

bool takeFrame(QByteArray &buffer, QByteArray *payload, bool *bad)
{
    *bad = false;
    if (buffer.size() < 4)
        return false;
    const quint32 n = qFromBigEndian<quint32>(buffer.constData());
    if (n == 0 || n > kMaxFrame) {
        *bad = true;
        return false;
    }
    if (quint32(buffer.size()) < n + 4)
        return false;
    *payload = buffer.mid(4, n);
    buffer.remove(0, n + 4);
    return true;
}

Msg begin(QDataStream &s)
{
    s.setVersion(QDataStream::Qt_6_8);
    quint8 t = 0;
    s >> t;
    return Msg(t);
}

std::optional<QVariant> transform(const QVariant &v, const Leaf &leaf)
{
    const int id = v.metaType().id();
    if (id == QMetaType::QVariantList) {
        const QVariantList in = v.toList();
        QVariantList out;
        bool changed = false;
        for (qsizetype i = 0; i < in.size(); ++i) {
            std::optional<QVariant> t = transform(in.at(i), leaf);
            if (t && !changed) {
                changed = true;
                out = in;
            }
            if (t)
                out[i] = std::move(*t);
        }
        return changed ? std::optional<QVariant>(QVariant(out)) : std::nullopt;
    }
    if (id == QMetaType::QVariantMap) {
        const QVariantMap in = v.toMap();
        QVariantMap out;
        bool changed = false;
        for (auto it = in.cbegin(); it != in.cend(); ++it) {
            std::optional<QVariant> t = transform(it.value(), leaf);
            if (t && !changed) {
                changed = true;
                out = in;
            }
            if (t)
                out.insert(it.key(), std::move(*t));
        }
        return changed ? std::optional<QVariant>(QVariant(out)) : std::nullopt;
    }
    return leaf(v);
}

} // namespace Wire

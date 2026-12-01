#include "Attach.h"

#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>

QByteArray Attach::clipboardImage() const
{
    const auto *cb = QGuiApplication::clipboard();
    if (!cb || !cb->mimeData() || !cb->mimeData()->hasImage())
        return {};
    const QImage img = qvariant_cast<QImage>(cb->mimeData()->imageData());
    if (img.isNull())
        return {};
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    return img.save(&buf, "PNG") ? png : QByteArray();
}

QStringList Attach::clipboardFiles() const
{
    QStringList out;
    const auto *cb = QGuiApplication::clipboard();
    if (!cb || !cb->mimeData() || !cb->mimeData()->hasUrls())
        return out;
    for (const QUrl &u : cb->mimeData()->urls())
        if (u.isLocalFile() && QFileInfo(u.toLocalFile()).isFile())
            out << u.toLocalFile();
    return out;
}

QString Attach::localPath(const QString &urlOrPath) const
{
    if (urlOrPath.startsWith(QLatin1String("file:")))
        return QUrl(urlOrPath).toLocalFile();
    return urlOrPath.contains(QLatin1String("://")) ? QString() : urlOrPath;
}

QByteArray Attach::readFile(const QString &urlOrPath) const
{
    // QFile opens content:// documents too (Android), by their URL.
    QFile f(urlOrPath.startsWith(QLatin1String("content:")) ? urlOrPath : localPath(urlOrPath));
    if (!f.open(QIODevice::ReadOnly) || (f.size() > kMaxBytes))
        return {};
    return f.read(kMaxBytes + 1).left(kMaxBytes);
}

QString Attach::fileName(const QString &urlOrPath) const
{
    QString p = urlOrPath;
    if (p.contains(QLatin1String("://")))
        p = QUrl::fromPercentEncoding(p.toUtf8()); // content://…/document/primary%3ADCIM%2FCamera%2FIMG.jpg
    return p.mid(int(qMax(p.lastIndexOf(QLatin1Char('/')), p.lastIndexOf(QLatin1Char(':')))) + 1);
}

bool Attach::isImageName(const QString &name) const
{
    static const QStringList ext = {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"),
                                    QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("heic")};
    return ext.contains(QFileInfo(name).suffix().toLower());
}

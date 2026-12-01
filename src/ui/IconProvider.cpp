#include "IconProvider.h"

#include <QColor>
#include <QFile>
#include <QPainter>
#include <QSvgRenderer>

IconProvider::IconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage IconProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    const qsizetype slash = id.indexOf(QLatin1Char('/'));
    // "<rrggbb>[.sq]/<name>": ".sq" draws the strokes thinner with square caps and mitred joins (flat themes).
    QString colorPart = id.left(slash);
    const bool square = colorPart.endsWith(QLatin1String(".sq"));
    if (square)
        colorPart.chop(3);
    const QColor color = QColor::fromString(QLatin1Char('#') + colorPart);
    QSvgRenderer svg;
    QFile f(QStringLiteral(":/assets/icons/%1.svg").arg(id.mid(slash + 1)));
    if (f.open(QIODevice::ReadOnly)) {
        QByteArray data = f.readAll();
        if (square) {
            data.replace("stroke-linecap=\"round\"", "stroke-linecap=\"square\"");
            data.replace("stroke-linejoin=\"round\"", "stroke-linejoin=\"miter\"");
            data.replace("stroke-width=\"1.8\"", "stroke-width=\"1.6\"");
        }
        svg.load(data);
    }
    const QSize sz = requestedSize.isValid() ? requestedSize : svg.defaultSize().expandedTo(QSize(1, 1));
    if (size)
        *size = sz;
    QImage img(sz, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    if (!svg.isValid())
        return img;
    QPainter p(&img);
    svg.render(&p);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(img.rect(), color.isValid() ? color : QColor(Qt::black));
    return img;
}

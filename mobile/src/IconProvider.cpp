#include "IconProvider.h"

#include <QColor>
#include <QPainter>
#include <QSvgRenderer>

IconProvider::IconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage IconProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    const qsizetype slash = id.indexOf(QLatin1Char('/'));
    const QColor color = QColor::fromString(QLatin1Char('#') + id.left(slash));
    QSvgRenderer svg(QStringLiteral(":/assets/icons/%1.svg").arg(id.mid(slash + 1)));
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

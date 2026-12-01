#pragma once

#include <QQuickImageProvider>

// `image://icon/<rrggbb|aarrggbb>/<name>`: a monochrome SVG from qrc:/assets/icons tinted with the color.
// Same as the desktop app: one decoded image per (name, color, size), shared through the pixmap cache.
class IconProvider : public QQuickImageProvider
{
public:
    IconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};

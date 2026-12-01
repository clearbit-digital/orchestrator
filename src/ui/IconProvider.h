#pragma once

#include <QQuickImageProvider>

// `image://icon/<rrggbb|aarrggbb>/<name>`: a monochrome SVG from qrc:/assets/icons tinted with the color.
// Replaces QtQuick.Controls' IconImage, which probes the icon theme on disk for every instance and
// recolors per item; these share one decoded image per (name, color, size) through the pixmap cache.
class IconProvider : public QQuickImageProvider
{
public:
    IconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};

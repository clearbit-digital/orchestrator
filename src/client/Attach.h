#pragma once

#include <QByteArray>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

// QML singleton `Attach` (desktop window and phone app): what the composer needs from this computer to
// attach things to a message: the clipboard, and the bytes of a picked / dropped file. Files are then
// stored by the server (App.saveAttachment) or, for a file that already is on the server's computer, used
// where they are.
class Attach : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit Attach(QObject *parent = nullptr) : QObject(parent) {}

    // Largest file read for an attachment (it goes through the connection to the server in one piece).
    static constexpr qint64 kMaxBytes = 64 << 20;

    // The clipboard's image as PNG bytes ("" when there is none).
    Q_INVOKABLE QByteArray clipboardImage() const;
    // Local paths of the files the clipboard holds (copied in a file manager).
    Q_INVOKABLE QStringList clipboardFiles() const;
    // Contents of a file given as a file:// or content:// URL or a path ("" if unreadable or over kMaxBytes).
    Q_INVOKABLE QByteArray readFile(const QString &urlOrPath) const;
    // Local path of a file:// URL (a plain path stays as it is; content:// URLs have none: "").
    Q_INVOKABLE QString localPath(const QString &urlOrPath) const;
    // File name of a URL or path ("photo.jpg").
    Q_INVOKABLE QString fileName(const QString &urlOrPath) const;
    // Whether the name looks like an image (by extension).
    Q_INVOKABLE bool isImageName(const QString &name) const;
};

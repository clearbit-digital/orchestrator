#include "ClipboardGuard.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QQuickItem>
#include <QSet>
#include <QWindow>

namespace {
// Fields created since the last change (dialogs, delegates, popups): both trees, since a closed popup's
// items are only reachable through their QObject parents and a view's delegates only as child items.
void detach(QClipboard *cb, QObject *o, QSet<QObject *> &seen)
{
    if (seen.contains(o))
        return;
    seen.insert(o);
    if (o->inherits("QQuickTextInput"))
        QObject::disconnect(cb, &QClipboard::dataChanged, o, nullptr);
    for (QObject *c : o->children())
        detach(cb, c, seen);
    if (auto *item = qobject_cast<QQuickItem *>(o))
        for (QQuickItem *c : item->childItems())
            detach(cb, c, seen);
}
} // namespace

void installClipboardGuard()
{
    QClipboard *cb = QGuiApplication::clipboard();
    if (!cb)
        return;
    // Connected before any field, so it runs first in each emission; the connections it removes are skipped
    // in that same emission.
    QObject::connect(cb, &QClipboard::dataChanged, cb, [cb] {
        QSet<QObject *> seen;
        for (QWindow *w : QGuiApplication::allWindows())
            detach(cb, w, seen);
    });
}

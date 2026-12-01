#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QtWebEngineQuick>
#include <QTest>
#include <QTimer>
#include <QJSValue>

struct Backend : QObject {
    Q_OBJECT
public:
    QQuickWindow *w = nullptr;
    QObject *root = nullptr;
    void js(const QString &code) { QMetaObject::invokeMethod(root, "run", Q_ARG(QVariant, code), Q_ARG(QVariant, QVariant())); }
signals:
    void loadedSig();
public slots:
    void loaded() {
        qInfo("== loaded");
        // 1: JS-level synthetic click
        js("document.getElementById('b').click(); document.title");
        qInfo("== JS .click() sent");
        QTimer::singleShot(500, this, [this] {
            qInfo("== QTest mouse click at (150,140) via window");
            QTest::mouseClick(w, Qt::LeftButton, {}, QPoint(150, 140));
        });
        QTimer::singleShot(1200, this, [this] {
            qInfo("== QTest click into input, then type 'hi'");
            QTest::mouseClick(w, Qt::LeftButton, {}, QPoint(150, 320));
            QTest::keyClick(w, Qt::Key_H); QTest::keyClick(w, Qt::Key_I);
        });
        QTimer::singleShot(2200, this, [this] {
            js("console.log('VALUE=' + document.getElementById('i').value)");
        });
        QTimer::singleShot(3000, qApp, &QCoreApplication::quit);
    }
};

int main(int argc, char **argv) {
    QtWebEngineQuick::initialize();
    QGuiApplication app(argc, argv);
    Backend be;
    QQmlApplicationEngine eng;
    eng.rootContext()->setContextProperty("backend", &be);
    eng.load(QUrl::fromLocalFile(QCoreApplication::applicationDirPath() + "/../src/main.qml"));
    be.root = eng.rootObjects().value(0);
    be.w = qobject_cast<QQuickWindow*>(be.root);
    return app.exec();
}
#include "main.moc"

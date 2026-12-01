#pragma once

#include <QByteArray>
#include <QColor>
#include <QFont>
#include <QList>
#include <QPoint>
#include <QQuickPaintedItem>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <QtQml/qqmlregistration.h>

extern "C" {
#include <vterm.h>
}

class QSocketNotifier;

// A terminal emulator item: libvterm for the VT state machine, forkpty for the
// child process, QPainter for rendering. Scrollback, mouse wheel, selection
// (Ctrl+Shift+C / Ctrl+Shift+V), bracketed paste and resize are supported.
class TerminalItem : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString program READ program WRITE setProgram NOTIFY programChanged)
    Q_PROPERTY(QStringList arguments READ arguments WRITE setArguments NOTIFY argumentsChanged)
    Q_PROPERTY(QString workingDirectory READ workingDirectory WRITE setWorkingDirectory NOTIFY workingDirectoryChanged)
    // "KEY=VALUE" list for the child; empty = inherit the app environment.
    Q_PROPERTY(QStringList environment READ environment WRITE setEnvironment NOTIFY environmentChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY fontChanged)
    Q_PROPERTY(int fontPixelSize READ fontPixelSize WRITE setFontPixelSize NOTIFY fontChanged)
    Q_PROPERTY(QColor foreground READ foreground WRITE setForeground NOTIFY colorsChanged)
    Q_PROPERTY(QColor background READ background WRITE setBackground NOTIFY colorsChanged)
    Q_PROPERTY(QColor cursorColor READ cursorColor WRITE setCursorColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor selectionColor READ selectionColor WRITE setSelectionColor NOTIFY colorsChanged)
    Q_PROPERTY(qreal renderScale READ renderScale WRITE setRenderScale NOTIFY renderScaleChanged)
    Q_PROPERTY(int columns READ columns NOTIFY sizeChanged)
    Q_PROPERTY(int rows READ rows NOTIFY sizeChanged)
    Q_PROPERTY(int scrollOffset READ scrollOffset WRITE setScrollOffset NOTIFY scrollChanged)
    Q_PROPERTY(int scrollbackLines READ scrollbackLines NOTIFY scrollChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)

public:
    explicit TerminalItem(QQuickItem *parent = nullptr);
    ~TerminalItem() override;

    QString program() const { return m_program; }
    void setProgram(const QString &p);
    QStringList arguments() const { return m_args; }
    void setArguments(const QStringList &a);
    QString workingDirectory() const { return m_cwd; }
    QStringList environment() const { return m_env; }
    void setEnvironment(const QStringList &env);
    void setWorkingDirectory(const QString &d);
    bool running() const { return m_pid > 0; }
    QString title() const { return m_title; }
    QString fontFamily() const { return m_font.family(); }
    void setFontFamily(const QString &f);
    int fontPixelSize() const { return m_font.pixelSize(); }
    void setFontPixelSize(int px);
    QColor foreground() const { return m_fg; }
    void setForeground(const QColor &c);
    QColor background() const { return m_bg; }
    void setBackground(const QColor &c);
    QColor cursorColor() const { return m_cursorColor; }
    void setCursorColor(const QColor &c);
    QColor selectionColor() const { return m_selColor; }
    void setSelectionColor(const QColor &c);
    qreal renderScale() const { return m_renderScale; }
    void setRenderScale(qreal s);
    int columns() const { return m_cols; }
    int rows() const { return m_rows; }
    int scrollOffset() const { return m_scrollOffset; }
    void setScrollOffset(int off);
    int scrollbackLines() const { return int(m_scrollback.size()); }
    bool hasSelection() const { return m_selActive && m_selStart != m_selEnd; }

    Q_INVOKABLE bool start();
    Q_INVOKABLE void sendText(const QString &text);    // raw input to the child
    Q_INVOKABLE void paste(const QString &text);       // honours bracketed paste
    Q_INVOKABLE void pasteClipboard();
    Q_INVOKABLE void copySelection();
    Q_INVOKABLE QString selectedText() const;
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void terminate();
    Q_INVOKABLE void scrollToBottom() { setScrollOffset(0); }

    void paint(QPainter *painter) override;

signals:
    void programChanged();
    void argumentsChanged();
    void workingDirectoryChanged();
    void environmentChanged();
    void runningChanged();
    void titleChanged();
    void fontChanged();
    void colorsChanged();
    void renderScaleChanged();
    void sizeChanged();
    void scrollChanged();
    void selectionChanged();
    void finished(int exitCode);
    void bell();

protected:
    bool event(QEvent *e) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void keyPressEvent(QKeyEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery q) const override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void focusInEvent(QFocusEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;

private:
    // libvterm callbacks
    static int cbDamage(VTermRect rect, void *user);
    static int cbMoveCursor(VTermPos pos, VTermPos oldpos, int visible, void *user);
    static int cbSetTermProp(VTermProp prop, VTermValue *val, void *user);
    static int cbBell(void *user);
    static int cbPushLine(int cols, const VTermScreenCell *cells, void *user);
    static int cbPopLine(int cols, VTermScreenCell *cells, void *user);
    static int cbClearScrollback(void *user);
    static void cbOutput(const char *s, size_t len, void *user);

    void updateMetrics();
    void resizeTerminal();
    void applyPalette();
    void readPty();
    void writePty(const QByteArray &data);
    void flushWrites();
    void reap();
    void scheduleUpdate();
    void updateTextureSize();
    QColor toQColor(VTermColor c, bool fg) const;
    VTermModifier mods(Qt::KeyboardModifiers m) const;
    QPoint cellAt(const QPointF &pos) const;   // x = col, y = line (negative = scrollback)
    bool cellFor(int line, int col, VTermScreenCell *cell) const;
    bool mouseReporting() const { return m_mouseMode != VTERM_PROP_MOUSE_NONE; }
    bool inSelection(int line, int col) const;
    QString lineText(int line, int fromCol, int toCol) const;

    VTerm *m_vt = nullptr;
    VTermScreen *m_screen = nullptr;
    VTermScreenCallbacks m_cbs{};

    QString m_program;
    QStringList m_args;
    QString m_cwd;
    QStringList m_env;
    QString m_title;
    QByteArray m_titleBuf;

    int m_masterFd = -1;
    int m_pid = -1;
    QSocketNotifier *m_readNotifier = nullptr;
    QSocketNotifier *m_writeNotifier = nullptr;
    QByteArray m_pendingWrite;
    QTimer m_reapTimer;

    QFont m_font;
    QFont m_fontBold;
    QFont m_fontItalic;
    QFont m_fontBoldItalic;
    qreal m_cellW = 8;
    qreal m_cellH = 16;
    qreal m_ascent = 12;
    int m_cols = 80;
    int m_rows = 24;
    qreal m_renderScale = 1.0;

    QColor m_fg = QColor(0xd5, 0xd7, 0xdf);
    QColor m_bg = QColor(0x09, 0x0a, 0x0c);
    QColor m_cursorColor = QColor(0xec, 0xec, 0xf1);
    QColor m_selColor = QColor(124, 127, 247, 110);

    VTermPos m_cursor{0, 0};
    bool m_cursorVisible = true;
    bool m_cursorBlinkOn = true;
    int m_cursorShape = VTERM_PROP_CURSORSHAPE_BLOCK;
    bool m_altScreen = false;
    int m_mouseMode = VTERM_PROP_MOUSE_NONE;
    QTimer m_blinkTimer;
    bool m_updatePending = false;

    QList<QVector<VTermScreenCell>> m_scrollback;
    int m_scrollbackMax = 5000;
    int m_scrollOffset = 0;

    // selection in (col, line) space; line < 0 = scrollback
    bool m_selActive = false;
    bool m_selecting = false;
    QPoint m_selStart;
    QPoint m_selEnd;

    int m_mouseButtonsDown = 0;
    QString m_preedit;
};

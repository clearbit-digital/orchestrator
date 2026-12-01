#include "TerminalItem.h"

#include <QClipboard>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QSocketNotifier>
#include <QtMath>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <vector>

extern char **environ;

namespace {
constexpr qreal kPadX = 10;
constexpr qreal kPadY = 8;

struct Rgb { quint8 r, g, b; };
// ANSI palette tuned to the app theme.
constexpr Rgb kPalette[16] = {
    {0x4a, 0x4e, 0x5a}, {0xf1, 0x6b, 0x6b}, {0x3f, 0xcf, 0x8e}, {0xf2, 0xb5, 0x44},
    {0x5a, 0xa9, 0xff}, {0xc4, 0xa7, 0xff}, {0x3c, 0xcf, 0xbf}, {0xc9, 0xcc, 0xd6},
    {0x70, 0x74, 0x82}, {0xff, 0x8f, 0x8f}, {0x7e, 0xe2, 0xa8}, {0xf7, 0xcd, 0x73},
    {0x8c, 0xc4, 0xff}, {0xd8, 0xc4, 0xff}, {0x6f, 0xe0, 0xd2}, {0xf2, 0xf3, 0xf7},
};

bool sameAttrs(const VTermScreenCell &a, const VTermScreenCell &b)
{
    return a.attrs.bold == b.attrs.bold && a.attrs.italic == b.attrs.italic && a.attrs.underline == b.attrs.underline
        && a.attrs.reverse == b.attrs.reverse && a.attrs.strike == b.attrs.strike && a.attrs.conceal == b.attrs.conceal
        && vterm_color_is_equal(&a.fg, &b.fg) && vterm_color_is_equal(&a.bg, &b.bg);
}

QString cellString(const VTermScreenCell &cell)
{
    QString s;
    for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i]; ++i) {
        const char32_t c = cell.chars[i];
        s += QString::fromUcs4(&c, 1);
    }
    return s;
}

bool isWordChar(const QString &s)
{
    if (s.isEmpty())
        return false;
    const QChar c = s.at(0);
    return c.isLetterOrNumber() || QStringLiteral("-_./~:@+%#").contains(c);
}
} // namespace

TerminalItem::TerminalItem(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setFlag(ItemAcceptsInputMethod, true);
    setAcceptedMouseButtons(Qt::AllButtons);
    setActiveFocusOnTab(true);
    setOpaquePainting(true);
    setFillColor(m_bg);
    setCursor(QCursor(Qt::IBeamCursor));

    m_font = QFont(QStringLiteral("Source Code Pro"));
    m_font.setStyleHint(QFont::Monospace);
    m_font.setFixedPitch(true);
    m_font.setKerning(false);
    m_font.setPixelSize(13);
    updateMetrics();

    m_vt = vterm_new(m_rows, m_cols);
    vterm_set_utf8(m_vt, 1);
    vterm_output_set_callback(m_vt, &TerminalItem::cbOutput, this);
    m_screen = vterm_obtain_screen(m_vt);
    m_cbs.damage = &TerminalItem::cbDamage;
    m_cbs.movecursor = &TerminalItem::cbMoveCursor;
    m_cbs.settermprop = &TerminalItem::cbSetTermProp;
    m_cbs.bell = &TerminalItem::cbBell;
    m_cbs.sb_pushline = &TerminalItem::cbPushLine;
    m_cbs.sb_popline = &TerminalItem::cbPopLine;
    m_cbs.sb_clear = &TerminalItem::cbClearScrollback;
    vterm_screen_set_callbacks(m_screen, &m_cbs, this);
    vterm_screen_enable_altscreen(m_screen, 1);
    vterm_screen_enable_reflow(m_screen, true);
    vterm_screen_set_damage_merge(m_screen, VTERM_DAMAGE_SCROLL);
    applyPalette();
    vterm_screen_reset(m_screen, 1);

    m_blinkTimer.setInterval(530);
    connect(&m_blinkTimer, &QTimer::timeout, this, [this] {
        m_cursorBlinkOn = !m_cursorBlinkOn;
        update();
    });
    m_reapTimer.setInterval(250);
    connect(&m_reapTimer, &QTimer::timeout, this, &TerminalItem::reap);
}

TerminalItem::~TerminalItem()
{
    terminate();
    if (m_vt)
        vterm_free(m_vt);
}

// ---------------------------------------------------------------------------
// properties

void TerminalItem::setProgram(const QString &p)
{
    if (p == m_program)
        return;
    m_program = p;
    emit programChanged();
}

void TerminalItem::setArguments(const QStringList &a)
{
    if (a == m_args)
        return;
    m_args = a;
    emit argumentsChanged();
}

void TerminalItem::setEnvironment(const QStringList &env)
{
    if (env == m_env)
        return;
    m_env = env;
    emit environmentChanged();
}

void TerminalItem::setWorkingDirectory(const QString &d)
{
    if (d == m_cwd)
        return;
    m_cwd = d;
    emit workingDirectoryChanged();
}

void TerminalItem::setFontFamily(const QString &f)
{
    if (f == m_font.family())
        return;
    m_font.setFamily(f);
    updateMetrics();
    resizeTerminal();
    emit fontChanged();
    update();
}

void TerminalItem::setFontPixelSize(int px)
{
    if (px <= 0 || px == m_font.pixelSize())
        return;
    m_font.setPixelSize(px);
    updateMetrics();
    resizeTerminal();
    emit fontChanged();
    update();
}

void TerminalItem::setForeground(const QColor &c)
{
    if (c == m_fg)
        return;
    m_fg = c;
    applyPalette();
    emit colorsChanged();
    update();
}

void TerminalItem::setBackground(const QColor &c)
{
    if (c == m_bg)
        return;
    m_bg = c;
    setFillColor(c);
    applyPalette();
    emit colorsChanged();
    update();
}

void TerminalItem::setCursorColor(const QColor &c)
{
    if (c == m_cursorColor)
        return;
    m_cursorColor = c;
    emit colorsChanged();
    update();
}

void TerminalItem::setSelectionColor(const QColor &c)
{
    if (c == m_selColor)
        return;
    m_selColor = c;
    emit colorsChanged();
    update();
}

void TerminalItem::setRenderScale(qreal s)
{
    if (s <= 0 || qFuzzyCompare(s, m_renderScale))
        return;
    m_renderScale = s;
    updateTextureSize();
    emit renderScaleChanged();
    update();
}

void TerminalItem::setScrollOffset(int off)
{
    off = qBound(0, off, int(m_scrollback.size()));
    if (off == m_scrollOffset)
        return;
    m_scrollOffset = off;
    emit scrollChanged();
    update();
}

void TerminalItem::updateMetrics()
{
    m_fontBold = m_font;
    m_fontBold.setWeight(QFont::Bold);
    m_fontItalic = m_font;
    m_fontItalic.setItalic(true);
    m_fontBoldItalic = m_fontBold;
    m_fontBoldItalic.setItalic(true);
    const QFontMetricsF fm(m_font);
    m_cellW = fm.horizontalAdvance(QLatin1Char('M'));
    m_cellH = qCeil(fm.height() * 1.12);
    m_ascent = (m_cellH - fm.height()) / 2.0 + fm.ascent();
}

void TerminalItem::updateTextureSize()
{
    const QSizeF sz = boundingRect().size() * m_renderScale;
    setTextureSize(QSize(qMax(1, qCeil(sz.width())), qMax(1, qCeil(sz.height()))));
}

void TerminalItem::applyPalette()
{
    if (!m_vt)
        return;
    VTermState *state = vterm_obtain_state(m_vt);
    VTermColor fg, bg;
    vterm_color_rgb(&fg, quint8(m_fg.red()), quint8(m_fg.green()), quint8(m_fg.blue()));
    vterm_color_rgb(&bg, quint8(m_bg.red()), quint8(m_bg.green()), quint8(m_bg.blue()));
    vterm_screen_set_default_colors(m_screen, &fg, &bg);
    for (int i = 0; i < 16; ++i) {
        VTermColor c;
        vterm_color_rgb(&c, kPalette[i].r, kPalette[i].g, kPalette[i].b);
        vterm_state_set_palette_color(state, i, &c);
    }
}

// ---------------------------------------------------------------------------
// process

bool TerminalItem::start()
{
    if (m_pid > 0)
        return true;

    QString prog = m_program;
    QStringList args = m_args;
    if (prog.isEmpty()) {
        prog = qEnvironmentVariable("SHELL", QStringLiteral("/bin/bash"));
        args.clear();
    }

    // Prepare everything before fork(): no allocation in the child.
    QList<QByteArray> argBytes;
    argBytes << QFile::encodeName(prog);
    for (const QString &a : std::as_const(args))
        argBytes << a.toLocal8Bit();
    std::vector<char *> argv;
    for (QByteArray &b : argBytes)
        argv.push_back(b.data());
    argv.push_back(nullptr);

    // Child environment: the explicit `environment` list when given (the backend
    // strips variables that would tie a `claude` started here to an outer session),
    // otherwise the app's own environment. TERM/COLORTERM are always ours.
    QList<QByteArray> envBytes;
    auto keep = [](const QByteArray &kv) {
        return !(kv.startsWith("TERM=") || kv.startsWith("COLORTERM=") || kv.startsWith("TERM_PROGRAM="));
    };
    if (!m_env.isEmpty()) {
        for (const QString &kv : std::as_const(m_env)) {
            const QByteArray b = kv.toLocal8Bit();
            if (b.contains('=') && keep(b))
                envBytes << b;
        }
    } else {
        for (char **e = environ; e && *e; ++e) {
            const QByteArray kv(*e);
            if (keep(kv))
                envBytes << kv;
        }
    }
    envBytes << QByteArray("TERM=xterm-256color") << QByteArray("COLORTERM=truecolor")
             << QByteArray("TERM_PROGRAM=Orchestrator");
    std::vector<char *> envp;
    for (QByteArray &b : envBytes)
        envp.push_back(b.data());
    envp.push_back(nullptr);

    QString cwd = m_cwd;
    if (cwd.startsWith(QLatin1Char('~')))
        cwd = QDir::homePath() + cwd.mid(1);
    if (cwd.isEmpty() || !QDir(cwd).exists())
        cwd = QDir::homePath();
    const QByteArray cwdBytes = QFile::encodeName(cwd);

    struct winsize ws {};
    ws.ws_row = static_cast<unsigned short>(m_rows);
    ws.ws_col = static_cast<unsigned short>(m_cols);
    ws.ws_xpixel = static_cast<unsigned short>(m_cols * m_cellW);
    ws.ws_ypixel = static_cast<unsigned short>(m_rows * m_cellH);

    int master = -1;
    const pid_t pid = forkpty(&master, nullptr, nullptr, &ws);
    if (pid < 0) {
        const QByteArray msg = "\x1b[31mCould not create a pseudo-terminal.\x1b[0m\r\n";
        vterm_input_write(m_vt, msg.constData(), size_t(msg.size()));
        update();
        return false;
    }
    if (pid == 0) {
        // child
        if (::chdir(cwdBytes.constData()) != 0) {
        }
        ::signal(SIGINT, SIG_DFL);
        ::signal(SIGQUIT, SIG_DFL);
        ::signal(SIGPIPE, SIG_DFL);
        ::signal(SIGCHLD, SIG_DFL);
#ifdef __APPLE__
        extern char **environ; // no execvpe on macOS: install the environment, then search PATH
        environ = envp.data();
        ::execvp(argv[0], argv.data());
#else
        ::execvpe(argv[0], argv.data(), envp.data());
#endif
        static const char msg[] = "\r\n\x1b[31morchestrator: could not start the program\x1b[0m\r\n";
        (void)::write(STDERR_FILENO, msg, sizeof(msg) - 1);
        ::_exit(127);
    }

    m_pid = pid;
    m_masterFd = master;
    ::fcntl(m_masterFd, F_SETFL, ::fcntl(m_masterFd, F_GETFL) | O_NONBLOCK);
    ::fcntl(m_masterFd, F_SETFD, FD_CLOEXEC);
    m_readNotifier = new QSocketNotifier(m_masterFd, QSocketNotifier::Read, this);
    connect(m_readNotifier, &QSocketNotifier::activated, this, &TerminalItem::readPty);
    m_writeNotifier = new QSocketNotifier(m_masterFd, QSocketNotifier::Write, this);
    m_writeNotifier->setEnabled(false);
    connect(m_writeNotifier, &QSocketNotifier::activated, this, &TerminalItem::flushWrites);
    m_reapTimer.start();
    if (hasActiveFocus())
        m_blinkTimer.start();
    emit runningChanged();
    return true;
}

void TerminalItem::terminate()
{
    if (m_pid > 0) {
        ::kill(m_pid, SIGHUP);
        // give it a moment, then make sure
        for (int i = 0; i < 20; ++i) {
            int status = 0;
            if (::waitpid(m_pid, &status, WNOHANG) == m_pid) {
                m_pid = -1;
                break;
            }
            ::usleep(5000);
        }
        if (m_pid > 0) {
            ::kill(m_pid, SIGKILL);
            ::waitpid(m_pid, nullptr, 0);
            m_pid = -1;
        }
    }
    m_reapTimer.stop();
    delete m_readNotifier;
    m_readNotifier = nullptr;
    delete m_writeNotifier;
    m_writeNotifier = nullptr;
    if (m_masterFd >= 0) {
        ::close(m_masterFd);
        m_masterFd = -1;
    }
}

void TerminalItem::reap()
{
    if (m_pid <= 0)
        return;
    int status = 0;
    const pid_t r = ::waitpid(m_pid, &status, WNOHANG);
    if (r != m_pid)
        return;
    // drain anything left
    if (m_masterFd >= 0) {
        char buf[16384];
        ssize_t n;
        while ((n = ::read(m_masterFd, buf, sizeof buf)) > 0)
            vterm_input_write(m_vt, buf, size_t(n));
        vterm_screen_flush_damage(m_screen);
    }
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    m_pid = -1;
    m_reapTimer.stop();
    m_blinkTimer.stop();
    delete m_readNotifier;
    m_readNotifier = nullptr;
    delete m_writeNotifier;
    m_writeNotifier = nullptr;
    ::close(m_masterFd);
    m_masterFd = -1;
    m_pendingWrite.clear();
    emit runningChanged();
    emit finished(code);
    update();
}

void TerminalItem::readPty()
{
    char buf[65536];
    bool eof = false;
    for (int i = 0; i < 16; ++i) {
        const ssize_t n = ::read(m_masterFd, buf, sizeof buf);
        if (n > 0) {
            vterm_input_write(m_vt, buf, size_t(n));
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
        eof = true; // EOF / EIO: the child side closed
        break;
    }
    vterm_screen_flush_damage(m_screen);
    scheduleUpdate();
    if (eof) {
        if (m_readNotifier)
            m_readNotifier->setEnabled(false);
        reap();
    }
}

void TerminalItem::writePty(const QByteArray &data)
{
    if (m_masterFd < 0 || data.isEmpty())
        return;
    m_pendingWrite += data;
    flushWrites();
}

void TerminalItem::flushWrites()
{
    while (!m_pendingWrite.isEmpty() && m_masterFd >= 0) {
        const ssize_t n = ::write(m_masterFd, m_pendingWrite.constData(), size_t(m_pendingWrite.size()));
        if (n > 0) {
            m_pendingWrite.remove(0, n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        break; // EAGAIN or error: wait for writability
    }
    if (m_writeNotifier)
        m_writeNotifier->setEnabled(!m_pendingWrite.isEmpty());
}

void TerminalItem::sendText(const QString &text)
{
    writePty(text.toUtf8());
}

void TerminalItem::paste(const QString &text)
{
    if (text.isEmpty() || m_pid <= 0)
        return;
    QString t = text;
    t.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
    t.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    setScrollOffset(0);
    vterm_keyboard_start_paste(m_vt);
    writePty(t.toUtf8());
    vterm_keyboard_end_paste(m_vt);
}

void TerminalItem::pasteClipboard()
{
    if (auto *cb = QGuiApplication::clipboard())
        paste(cb->text());
}

// ---------------------------------------------------------------------------
// libvterm callbacks

int TerminalItem::cbDamage(VTermRect, void *user)
{
    static_cast<TerminalItem *>(user)->scheduleUpdate();
    return 1;
}

int TerminalItem::cbMoveCursor(VTermPos pos, VTermPos, int visible, void *user)
{
    auto *self = static_cast<TerminalItem *>(user);
    self->m_cursor = pos;
    self->m_cursorVisible = visible;
    self->m_cursorBlinkOn = true;
    self->scheduleUpdate();
    return 1;
}

int TerminalItem::cbSetTermProp(VTermProp prop, VTermValue *val, void *user)
{
    auto *self = static_cast<TerminalItem *>(user);
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        self->m_cursorVisible = val->boolean;
        break;
    case VTERM_PROP_CURSORSHAPE:
        self->m_cursorShape = val->number;
        break;
    case VTERM_PROP_ALTSCREEN:
        self->m_altScreen = val->boolean;
        self->setScrollOffset(0);
        break;
    case VTERM_PROP_MOUSE:
        self->m_mouseMode = val->number;
        break;
    case VTERM_PROP_TITLE:
        if (val->string.initial)
            self->m_titleBuf.clear();
        self->m_titleBuf.append(val->string.str, qsizetype(val->string.len));
        if (val->string.final) {
            self->m_title = QString::fromUtf8(self->m_titleBuf).trimmed();
            emit self->titleChanged();
        }
        break;
    default:
        break;
    }
    self->scheduleUpdate();
    return 1;
}

int TerminalItem::cbBell(void *user)
{
    emit static_cast<TerminalItem *>(user)->bell();
    return 1;
}

int TerminalItem::cbPushLine(int cols, const VTermScreenCell *cells, void *user)
{
    auto *self = static_cast<TerminalItem *>(user);
    self->m_scrollback.append(QVector<VTermScreenCell>(cells, cells + cols));
    if (self->m_scrollback.size() > self->m_scrollbackMax)
        self->m_scrollback.removeFirst();
    else if (self->m_scrollOffset > 0)
        ++self->m_scrollOffset; // keep the viewport anchored while reading history
    if (self->m_selActive) {
        self->m_selStart.ry() -= 1;
        self->m_selEnd.ry() -= 1;
    }
    emit self->scrollChanged();
    return 1;
}

int TerminalItem::cbPopLine(int cols, VTermScreenCell *cells, void *user)
{
    auto *self = static_cast<TerminalItem *>(user);
    if (self->m_scrollback.isEmpty())
        return 0;
    const QVector<VTermScreenCell> line = self->m_scrollback.takeLast();
    VTermColor fg, bg;
    vterm_state_get_default_colors(vterm_obtain_state(self->m_vt), &fg, &bg);
    for (int c = 0; c < cols; ++c) {
        if (c < line.size()) {
            cells[c] = line.at(c);
        } else {
            cells[c] = VTermScreenCell{};
            cells[c].width = 1;
            cells[c].fg = fg;
            cells[c].bg = bg;
        }
    }
    self->m_scrollOffset = qMin(self->m_scrollOffset, int(self->m_scrollback.size()));
    emit self->scrollChanged();
    return 1;
}

int TerminalItem::cbClearScrollback(void *user)
{
    auto *self = static_cast<TerminalItem *>(user);
    self->m_scrollback.clear();
    self->m_scrollOffset = 0;
    emit self->scrollChanged();
    return 1;
}

void TerminalItem::cbOutput(const char *s, size_t len, void *user)
{
    static_cast<TerminalItem *>(user)->writePty(QByteArray(s, qsizetype(len)));
}

void TerminalItem::scheduleUpdate()
{
    if (m_updatePending)
        return;
    m_updatePending = true;
    QMetaObject::invokeMethod(this, [this] {
        m_updatePending = false;
        update();
    }, Qt::QueuedConnection);
}

// ---------------------------------------------------------------------------
// geometry

void TerminalItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        updateTextureSize();
        resizeTerminal();
    }
}

void TerminalItem::resizeTerminal()
{
    if (width() <= 0 || height() <= 0)
        return;
    const int cols = qMax(2, int((width() - 2 * kPadX) / m_cellW));
    const int rows = qMax(1, int((height() - 2 * kPadY) / m_cellH));
    if (cols == m_cols && rows == m_rows)
        return;
    m_cols = cols;
    m_rows = rows;
    vterm_set_size(m_vt, rows, cols);
    vterm_screen_flush_damage(m_screen);
    if (m_masterFd >= 0) {
        struct winsize ws {};
        ws.ws_row = static_cast<unsigned short>(rows);
        ws.ws_col = static_cast<unsigned short>(cols);
        ws.ws_xpixel = static_cast<unsigned short>(cols * m_cellW);
        ws.ws_ypixel = static_cast<unsigned short>(rows * m_cellH);
        ::ioctl(m_masterFd, TIOCSWINSZ, &ws);
    }
    emit sizeChanged();
    update();
}

// ---------------------------------------------------------------------------
// rendering

QColor TerminalItem::toQColor(VTermColor c, bool fg) const
{
    if (fg && VTERM_COLOR_IS_DEFAULT_FG(&c))
        return m_fg;
    if (!fg && VTERM_COLOR_IS_DEFAULT_BG(&c))
        return m_bg;
    vterm_screen_convert_color_to_rgb(m_screen, &c);
    return QColor(c.rgb.red, c.rgb.green, c.rgb.blue);
}

bool TerminalItem::cellFor(int line, int col, VTermScreenCell *cell) const
{
    if (line >= 0) {
        if (line >= m_rows || col >= m_cols)
            return false;
        return vterm_screen_get_cell(m_screen, VTermPos{line, col}, cell) != 0;
    }
    const int idx = int(m_scrollback.size()) + line;
    if (idx < 0 || idx >= m_scrollback.size())
        return false;
    const auto &l = m_scrollback.at(idx);
    if (col >= l.size())
        return false;
    *cell = l.at(col);
    return true;
}

bool TerminalItem::inSelection(int line, int col) const
{
    if (!m_selActive || m_selStart == m_selEnd)
        return false;
    QPoint a = m_selStart, b = m_selEnd;
    if (a.y() > b.y() || (a.y() == b.y() && a.x() > b.x()))
        std::swap(a, b);
    if (line < a.y() || line > b.y())
        return false;
    if (line == a.y() && col < a.x())
        return false;
    if (line == b.y() && col > b.x())
        return false;
    return true;
}

void TerminalItem::paint(QPainter *p)
{
    p->fillRect(boundingRect(), m_bg);
    p->setRenderHint(QPainter::TextAntialiasing, true);

    VTermColor defFg, defBg;
    vterm_state_get_default_colors(vterm_obtain_state(m_vt), &defFg, &defBg);
    VTermScreenCell blank{};
    blank.width = 1;
    blank.fg = defFg;
    blank.bg = defBg;

    for (int r = 0; r < m_rows; ++r) {
        const int line = r - m_scrollOffset;
        const qreal y = kPadY + r * m_cellH;
        int c = 0;
        while (c < m_cols) {
            VTermScreenCell cell;
            if (!cellFor(line, c, &cell))
                cell = blank;
            const int startCol = c;
            const bool wide = cell.width > 1;
            QString text = cellString(cell);
            bool ascii = text.isEmpty() || (text.size() == 1 && text.at(0).unicode() < 0x80);
            if (text.isEmpty())
                text = QStringLiteral(" ");
            c += qMax(1, int(cell.width));
            if (!wide) {
                // extend the run while attributes match
                while (c < m_cols) {
                    VTermScreenCell next;
                    if (!cellFor(line, c, &next))
                        next = blank;
                    if (next.width != 1 || !sameAttrs(cell, next))
                        break;
                    const QString t = cellString(next);
                    if (!t.isEmpty() && t.at(0).unicode() >= 0x80)
                        ascii = false;
                    text += t.isEmpty() ? QStringLiteral(" ") : t;
                    ++c;
                }
            }
            QColor fg = toQColor(cell.fg, true);
            QColor bg = toQColor(cell.bg, false);
            if (cell.attrs.reverse)
                std::swap(fg, bg);
            if (cell.attrs.bold && VTERM_COLOR_IS_INDEXED(&cell.fg) && cell.fg.indexed.idx < 8) {
                const Rgb &b = kPalette[cell.fg.indexed.idx + 8];
                fg = QColor(b.r, b.g, b.b);
            }
            const qreal x = kPadX + startCol * m_cellW;
            const qreal w = (c - startCol) * m_cellW;
            if (bg != m_bg)
                p->fillRect(QRectF(x, y, w, m_cellH), bg);
            if (!cell.attrs.conceal && !text.trimmed().isEmpty()) {
                p->setFont(cell.attrs.bold ? (cell.attrs.italic ? m_fontBoldItalic : m_fontBold)
                                           : (cell.attrs.italic ? m_fontItalic : m_font));
                p->setPen(fg);
                if (ascii) {
                    p->drawText(QPointF(x, y + m_ascent), text);
                } else {
                    // draw per character so fallback glyphs stay on the grid
                    int col = startCol;
                    for (int i = 0; i < text.size(); ++i) {
                        QString ch = text.at(i);
                        if (text.at(i).isHighSurrogate() && i + 1 < text.size())
                            ch += text.at(++i);
                        p->drawText(QPointF(kPadX + col * m_cellW, y + m_ascent), ch);
                        col += wide ? 2 : 1;
                    }
                }
            }
            if (cell.attrs.underline) {
                p->fillRect(QRectF(x, y + m_cellH - 2, w, 1), fg);
            }
            if (cell.attrs.strike) {
                p->fillRect(QRectF(x, y + m_cellH / 2, w, 1), fg);
            }
        }
        // selection overlay for this row
        if (m_selActive) {
            int s = -1;
            for (int col = 0; col <= m_cols; ++col) {
                const bool in = col < m_cols && inSelection(line, col);
                if (in && s < 0)
                    s = col;
                if (!in && s >= 0) {
                    p->fillRect(QRectF(kPadX + s * m_cellW, y, (col - s) * m_cellW, m_cellH), m_selColor);
                    s = -1;
                }
            }
        }
    }

    // cursor
    if (m_scrollOffset == 0 && m_cursorVisible && m_pid > 0) {
        const QRectF cr(kPadX + m_cursor.col * m_cellW, kPadY + m_cursor.row * m_cellH, m_cellW, m_cellH);
        if (hasActiveFocus()) {
            if (m_cursorBlinkOn) {
                if (m_cursorShape == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
                    p->fillRect(QRectF(cr.left(), cr.bottom() - 2, cr.width(), 2), m_cursorColor);
                } else if (m_cursorShape == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
                    p->fillRect(QRectF(cr.left(), cr.top(), 2, cr.height()), m_cursorColor);
                } else {
                    p->fillRect(cr, m_cursorColor);
                    VTermScreenCell cell;
                    if (vterm_screen_get_cell(m_screen, m_cursor, &cell)) {
                        const QString t = cellString(cell);
                        if (!t.isEmpty()) {
                            p->setFont(cell.attrs.bold ? m_fontBold : m_font);
                            p->setPen(m_bg);
                            p->drawText(QPointF(cr.left(), cr.top() + m_ascent), t);
                        }
                    }
                }
            }
        } else {
            p->setPen(QPen(m_cursorColor, 1));
            p->setBrush(Qt::NoBrush);
            p->drawRect(cr.adjusted(0.5, 0.5, -0.5, -0.5));
        }
    }

    // scrollback indicator
    if (m_scrollOffset > 0) {
        const QString t = QStringLiteral("↑ %1 lines").arg(m_scrollOffset);
        QFont f = m_font;
        f.setPixelSize(qMax(10, m_font.pixelSize() - 2));
        p->setFont(f);
        const QFontMetricsF fm(f);
        const QRectF badge(width() - fm.horizontalAdvance(t) - 28, 8, fm.horizontalAdvance(t) + 16, fm.height() + 8);
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(0x24, 0x26, 0x2e));
        p->drawRoundedRect(badge, 6, 6);
        p->setPen(QColor(0xb6, 0xb8, 0xc2));
        p->drawText(badge, Qt::AlignCenter, t);
    }
}

// ---------------------------------------------------------------------------
// input

VTermModifier TerminalItem::mods(Qt::KeyboardModifiers m) const
{
    int v = VTERM_MOD_NONE;
    if (m & Qt::ShiftModifier)
        v |= VTERM_MOD_SHIFT;
    if (m & Qt::AltModifier)
        v |= VTERM_MOD_ALT;
    if (m & Qt::ControlModifier)
        v |= VTERM_MOD_CTRL;
    return VTermModifier(v);
}

bool TerminalItem::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride) {
        auto *ke = static_cast<QKeyEvent *>(e);
        const auto m = ke->modifiers();
        const int k = ke->key();
        const bool ctrl = m & Qt::ControlModifier;
        const bool shift = m & Qt::ShiftModifier;
        // Keep app-level zoom, agent switching and Ctrl+Shift shortcuts working.
        const bool appKey = (ctrl && (k == Qt::Key_Equal || k == Qt::Key_Plus || k == Qt::Key_Minus || k == Qt::Key_0
                                      || (k >= Qt::Key_1 && k <= Qt::Key_9)))
                            || (ctrl && shift);
        if (!appKey && m_pid > 0) {
            e->accept();
            return true;
        }
    }
    return QQuickPaintedItem::event(e);
}

void TerminalItem::keyPressEvent(QKeyEvent *e)
{
    const auto qm = e->modifiers();
    const int key = e->key();
    if ((qm & Qt::ControlModifier) && (qm & Qt::ShiftModifier)) {
        if (key == Qt::Key_C) {
            copySelection();
            return;
        }
        if (key == Qt::Key_V) {
            pasteClipboard();
            return;
        }
    }
    if (qm & Qt::ShiftModifier) {
        if (key == Qt::Key_PageUp) {
            setScrollOffset(m_scrollOffset + qMax(1, m_rows - 1));
            return;
        }
        if (key == Qt::Key_PageDown) {
            setScrollOffset(m_scrollOffset - qMax(1, m_rows - 1));
            return;
        }
    }
    if (m_pid <= 0) {
        e->ignore();
        return;
    }

    VTermModifier mod = mods(qm & ~Qt::KeypadModifier);
    VTermKey vk = VTERM_KEY_NONE;
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter: vk = (qm & Qt::KeypadModifier) ? VTERM_KEY_KP_ENTER : VTERM_KEY_ENTER; break;
    case Qt::Key_Tab: vk = VTERM_KEY_TAB; break;
    case Qt::Key_Backtab: vk = VTERM_KEY_TAB; mod = VTermModifier(mod | VTERM_MOD_SHIFT); break;
    case Qt::Key_Backspace: vk = VTERM_KEY_BACKSPACE; break;
    case Qt::Key_Escape: vk = VTERM_KEY_ESCAPE; break;
    case Qt::Key_Up: vk = VTERM_KEY_UP; break;
    case Qt::Key_Down: vk = VTERM_KEY_DOWN; break;
    case Qt::Key_Left: vk = VTERM_KEY_LEFT; break;
    case Qt::Key_Right: vk = VTERM_KEY_RIGHT; break;
    case Qt::Key_Insert: vk = VTERM_KEY_INS; break;
    case Qt::Key_Delete: vk = VTERM_KEY_DEL; break;
    case Qt::Key_Home: vk = VTERM_KEY_HOME; break;
    case Qt::Key_End: vk = VTERM_KEY_END; break;
    case Qt::Key_PageUp: vk = VTERM_KEY_PAGEUP; break;
    case Qt::Key_PageDown: vk = VTERM_KEY_PAGEDOWN; break;
    default:
        if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
            vk = VTermKey(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
        break;
    }

    setScrollOffset(0);
    if (m_selActive)
        clearSelection();

    if (vk != VTERM_KEY_NONE) {
        vterm_keyboard_key(m_vt, vk, mod);
        return;
    }

    if (qm & Qt::ControlModifier) {
        // Legacy control codes (libvterm would emit CSI-u for some of these).
        int code = -1;
        if (key >= Qt::Key_A && key <= Qt::Key_Z)
            code = (key - Qt::Key_A + 1);
        else if (key == Qt::Key_Space || key == Qt::Key_At || key == Qt::Key_2)
            code = 0;
        else if (key == Qt::Key_BracketLeft || key == Qt::Key_3)
            code = 0x1b;
        else if (key == Qt::Key_Backslash || key == Qt::Key_4)
            code = 0x1c;
        else if (key == Qt::Key_BracketRight || key == Qt::Key_5)
            code = 0x1d;
        else if (key == Qt::Key_AsciiCircum || key == Qt::Key_6)
            code = 0x1e;
        else if (key == Qt::Key_Underscore || key == Qt::Key_Slash || key == Qt::Key_7)
            code = 0x1f;
        else if (key == Qt::Key_8 || key == Qt::Key_Question)
            code = 0x7f;
        if (code >= 0) {
            QByteArray b;
            if (qm & Qt::AltModifier)
                b += '\x1b';
            b += char(code);
            writePty(b);
            return;
        }
    }

    const QString text = e->text();
    if (text.isEmpty()) {
        e->ignore();
        return;
    }
    const VTermModifier tmod = VTermModifier(mod & VTERM_MOD_ALT);
    for (const char32_t c : text.toUcs4()) {
        if (c < 0x20 || c == 0x7f) {
            writePty(QByteArray(1, char(c)));
            continue;
        }
        vterm_keyboard_unichar(m_vt, c, tmod);
    }
}

void TerminalItem::inputMethodEvent(QInputMethodEvent *e)
{
    if (!e->commitString().isEmpty() && m_pid > 0) {
        setScrollOffset(0);
        for (const char32_t c : e->commitString().toUcs4())
            vterm_keyboard_unichar(m_vt, c, VTERM_MOD_NONE);
    }
    m_preedit = e->preeditString();
    e->accept();
    update();
}

QVariant TerminalItem::inputMethodQuery(Qt::InputMethodQuery q) const
{
    switch (q) {
    case Qt::ImCursorRectangle:
        return QRectF(kPadX + m_cursor.col * m_cellW, kPadY + m_cursor.row * m_cellH, m_cellW, m_cellH);
    case Qt::ImFont:
        return m_font;
    case Qt::ImEnabled:
        return true;
    default:
        return QQuickPaintedItem::inputMethodQuery(q);
    }
}

QPoint TerminalItem::cellAt(const QPointF &pos) const
{
    const int col = qBound(0, int((pos.x() - kPadX) / m_cellW), m_cols - 1);
    const int row = qBound(0, int((pos.y() - kPadY) / m_cellH), m_rows - 1);
    return QPoint(col, row - m_scrollOffset);
}

static int vtermButton(Qt::MouseButton b)
{
    switch (b) {
    case Qt::LeftButton: return 1;
    case Qt::MiddleButton: return 2;
    case Qt::RightButton: return 3;
    default: return 0;
    }
}

void TerminalItem::mousePressEvent(QMouseEvent *e)
{
    forceActiveFocus(Qt::MouseFocusReason);
    const QPoint cell = cellAt(e->position());
    if (mouseReporting() && !(e->modifiers() & Qt::ShiftModifier) && m_pid > 0 && m_scrollOffset == 0) {
        const int b = vtermButton(e->button());
        if (b) {
            vterm_mouse_move(m_vt, cell.y(), cell.x(), mods(e->modifiers()));
            vterm_mouse_button(m_vt, b, true, mods(e->modifiers()));
            ++m_mouseButtonsDown;
        }
        e->accept();
        return;
    }
    if (e->button() == Qt::MiddleButton) {
        if (auto *cb = QGuiApplication::clipboard())
            paste(cb->text(QClipboard::Selection));
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton) {
        m_selecting = true;
        m_selActive = true;
        m_selStart = m_selEnd = cell;
        emit selectionChanged();
        update();
    }
    e->accept();
}

void TerminalItem::mouseMoveEvent(QMouseEvent *e)
{
    const QPoint cell = cellAt(e->position());
    if (m_mouseButtonsDown > 0) {
        vterm_mouse_move(m_vt, cell.y(), cell.x(), mods(e->modifiers()));
        return;
    }
    if (m_selecting) {
        if (e->position().y() < 0)
            setScrollOffset(m_scrollOffset + 1);
        else if (e->position().y() > height())
            setScrollOffset(m_scrollOffset - 1);
        m_selEnd = cellAt(e->position());
        emit selectionChanged();
        update();
    }
}

void TerminalItem::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_mouseButtonsDown > 0) {
        const QPoint cell = cellAt(e->position());
        const int b = vtermButton(e->button());
        if (b) {
            vterm_mouse_move(m_vt, cell.y(), cell.x(), mods(e->modifiers()));
            vterm_mouse_button(m_vt, b, false, mods(e->modifiers()));
        }
        m_mouseButtonsDown = qMax(0, m_mouseButtonsDown - 1);
        return;
    }
    if (m_selecting) {
        m_selecting = false;
        if (m_selStart == m_selEnd) {
            clearSelection();
        } else if (auto *cb = QGuiApplication::clipboard()) {
            if (cb->supportsSelection())
                cb->setText(selectedText(), QClipboard::Selection);
        }
    }
}

void TerminalItem::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (mouseReporting() && m_pid > 0) {
        mousePressEvent(e);
        return;
    }
    const QPoint cell = cellAt(e->position());
    VTermScreenCell c;
    auto charAt = [&](int col) { return cellFor(cell.y(), col, &c) ? cellString(c) : QString(); };
    if (!isWordChar(charAt(cell.x())))
        return;
    int a = cell.x(), b = cell.x();
    while (a > 0 && isWordChar(charAt(a - 1)))
        --a;
    while (b < m_cols - 1 && isWordChar(charAt(b + 1)))
        ++b;
    m_selActive = true;
    m_selecting = false;
    m_selStart = QPoint(a, cell.y());
    m_selEnd = QPoint(b, cell.y());
    emit selectionChanged();
    update();
}

void TerminalItem::wheelEvent(QWheelEvent *e)
{
    const int steps = e->angleDelta().y() / 40; // ~3 lines per notch
    if (steps == 0) {
        e->accept();
        return;
    }
    if (mouseReporting() && m_pid > 0 && m_scrollOffset == 0) {
        const QPoint cell = cellAt(e->position());
        const int b = steps > 0 ? 4 : 5;
        for (int i = 0; i < qMin(5, qAbs(steps) / 3 + 1); ++i) {
            vterm_mouse_move(m_vt, cell.y(), cell.x(), VTERM_MOD_NONE);
            vterm_mouse_button(m_vt, b, true, VTERM_MOD_NONE);
        }
    } else if (m_altScreen && m_pid > 0) {
        for (int i = 0; i < qAbs(steps); ++i)
            vterm_keyboard_key(m_vt, steps > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
    } else {
        setScrollOffset(m_scrollOffset + steps);
    }
    e->accept();
}

void TerminalItem::focusInEvent(QFocusEvent *e)
{
    QQuickPaintedItem::focusInEvent(e);
    m_cursorBlinkOn = true;
    if (m_pid > 0)
        m_blinkTimer.start();
    update();
}

void TerminalItem::focusOutEvent(QFocusEvent *e)
{
    QQuickPaintedItem::focusOutEvent(e);
    m_blinkTimer.stop();
    m_cursorBlinkOn = true;
    update();
}

// ---------------------------------------------------------------------------
// selection

QString TerminalItem::lineText(int line, int fromCol, int toCol) const
{
    QString out;
    VTermScreenCell cell;
    for (int c = fromCol; c <= toCol && c < m_cols; ++c) {
        if (!cellFor(line, c, &cell)) {
            out += QLatin1Char(' ');
            continue;
        }
        const QString s = cellString(cell);
        out += s.isEmpty() ? QStringLiteral(" ") : s;
        if (cell.width > 1)
            ++c;
    }
    while (out.endsWith(QLatin1Char(' ')))
        out.chop(1);
    return out;
}

QString TerminalItem::selectedText() const
{
    if (!m_selActive || m_selStart == m_selEnd)
        return {};
    QPoint a = m_selStart, b = m_selEnd;
    if (a.y() > b.y() || (a.y() == b.y() && a.x() > b.x()))
        std::swap(a, b);
    QStringList lines;
    for (int line = a.y(); line <= b.y(); ++line) {
        const int from = line == a.y() ? a.x() : 0;
        const int to = line == b.y() ? b.x() : m_cols - 1;
        lines << lineText(line, from, to);
    }
    return lines.join(QLatin1Char('\n'));
}

void TerminalItem::copySelection()
{
    const QString t = selectedText();
    if (t.isEmpty())
        return;
    if (auto *cb = QGuiApplication::clipboard())
        cb->setText(t);
}

void TerminalItem::clearSelection()
{
    if (!m_selActive)
        return;
    m_selActive = false;
    m_selecting = false;
    emit selectionChanged();
    update();
}

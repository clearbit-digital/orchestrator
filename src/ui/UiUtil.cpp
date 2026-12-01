#include "UiUtil.h"

#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextList>

#include <vector>

namespace {

QString esc(const QString &s)
{
    QString out;
    out.reserve(s.size() + 8);
    for (const QChar ch : s) {
        switch (ch.unicode()) {
        case '<': out += QLatin1String("&lt;"); break;
        case '>': out += QLatin1String("&gt;"); break;
        case '&': out += QLatin1String("&amp;"); break;
        case '"': out += QLatin1String("&quot;"); break;
        default: out += ch;
        }
    }
    return out;
}

QString normLang(const QString &in)
{
    const QString l = in.trimmed().toLower();
    if (l == u"ts" || l == u"tsx" || l == u"js" || l == u"jsx" || l == u"typescript" || l == u"javascript"
        || l == u"mjs" || l == u"cjs" || l == u"qml" || l == u"vue" || l == u"svelte")
        return QStringLiteral("js");
    if (l == u"py" || l == u"python" || l == u"python3")
        return QStringLiteral("py");
    if (l == u"sh" || l == u"bash" || l == u"shell" || l == u"zsh" || l == u"console" || l == u"fish" || l == u"shellsession")
        return QStringLiteral("sh");
    if (l == u"c" || l == u"cpp" || l == u"c++" || l == u"h" || l == u"hpp" || l == u"cc" || l == u"cxx" || l == u"java"
        || l == u"kotlin" || l == u"kt" || l == u"swift" || l == u"cs" || l == u"csharp" || l == u"rust" || l == u"rs"
        || l == u"go" || l == u"golang" || l == u"scala" || l == u"dart" || l == u"zig")
        return QStringLiteral("c");
    if (l == u"json" || l == u"jsonc" || l == u"json5")
        return QStringLiteral("json");
    if (l == u"yaml" || l == u"yml" || l == u"toml" || l == u"ini" || l == u"conf" || l == u"cmake" || l == u"make"
        || l == u"makefile" || l == u"dockerfile" || l == u"rb" || l == u"ruby" || l == u"r" || l == u"perl")
        return QStringLiteral("yaml");
    if (l == u"diff" || l == u"patch")
        return QStringLiteral("diff");
    if (l == u"sql" || l == u"lua")
        return QStringLiteral("sql");
    if (l == u"css" || l == u"scss" || l == u"less")
        return QStringLiteral("css");
    if (l.isEmpty() || l == u"text" || l == u"txt" || l == u"plain" || l == u"plaintext" || l == u"output" || l == u"log")
        return QStringLiteral("text");
    return QStringLiteral("generic");
}

const QSet<QString> &kwJs()
{
    static const QSet<QString> s = {
        "const", "let", "var", "function", "return", "if", "else", "for", "while", "do", "switch", "case", "break",
        "continue", "new", "delete", "typeof", "instanceof", "in", "of", "class", "extends", "super", "this", "import",
        "export", "from", "default", "async", "await", "try", "catch", "finally", "throw", "yield", "interface", "type",
        "enum", "implements", "public", "private", "protected", "readonly", "static", "as", "satisfies", "null",
        "undefined", "true", "false", "void", "keyof", "declare", "namespace", "abstract", "property", "signal",
        "required", "alias"};
    return s;
}

const QSet<QString> &kwPy()
{
    static const QSet<QString> s = {
        "def", "class", "return", "if", "elif", "else", "for", "while", "in", "not", "and", "or", "is", "None", "True",
        "False", "import", "from", "as", "with", "try", "except", "finally", "raise", "lambda", "yield", "async",
        "await", "pass", "break", "continue", "global", "nonlocal", "del", "assert", "self", "match", "case"};
    return s;
}

const QSet<QString> &kwSh()
{
    static const QSet<QString> s = {
        "if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "until", "case", "esac", "function",
        "return", "export", "local", "unset", "exit", "source", "alias", "readonly", "shift", "sudo"};
    return s;
}

const QSet<QString> &kwC()
{
    static const QSet<QString> s = {
        "auto", "bool", "break", "case", "catch", "char", "class", "const", "constexpr", "continue", "default",
        "delete", "do", "double", "else", "enum", "explicit", "extern", "false", "float", "for", "friend", "if",
        "inline", "int", "long", "namespace", "new", "noexcept", "nullptr", "operator", "override", "private",
        "protected", "public", "return", "short", "signed", "sizeof", "static", "struct", "switch", "template", "this",
        "throw", "true", "try", "typedef", "typename", "union", "unsigned", "using", "virtual", "void", "volatile",
        "while", "include", "define", "pragma", "ifdef", "ifndef", "endif", "fn", "let", "mut", "impl", "pub", "use",
        "mod", "crate", "match", "self", "Self", "trait", "where", "loop", "move", "ref", "dyn", "async", "await",
        "func", "package", "defer", "chan", "select", "range", "map", "var", "type", "interface", "import", "nil",
        "final", "extends", "implements", "val", "fun", "when", "is", "as", "in", "null", "string", "u8", "u16",
        "u32", "u64", "i32", "i64", "usize", "f32", "f64", "str"};
    return s;
}

const QSet<QString> &kwJson()
{
    static const QSet<QString> s = {"true", "false", "null"};
    return s;
}

const QSet<QString> &kwSql()
{
    static const QSet<QString> s = {
        "select", "from", "where", "and", "or", "not", "insert", "into", "values", "update", "set", "delete", "create",
        "table", "index", "on", "join", "left", "right", "inner", "outer", "group", "by", "order", "limit", "as",
        "null", "is", "in", "primary", "key", "references", "alter", "drop", "local", "function", "end", "then",
        "if", "else", "return", "for", "do", "while", "true", "false", "nil"};
    return s;
}

const QSet<QString> &kwGeneric()
{
    static QSet<QString> s;
    if (s.isEmpty()) {
        s.unite(kwJs());
        s.unite(kwPy());
        s.unite(kwC());
    }
    return s;
}

} // namespace

UiUtil::UiUtil(QObject *parent)
    : QObject(parent)
{
}

void UiUtil::setAppFont(const QString &family)
{
    QFont f = QGuiApplication::font();
    f.setFamilies({family, QStringLiteral("Adwaita Sans"), QStringLiteral("Inter"), QStringLiteral("Roboto"),
                   QStringLiteral("DejaVu Sans")});
    QGuiApplication::setFont(f);
    // Items already created keep their font; the next start picks the family up before the QML loads (main.cpp).
    QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("ui-local")).setValue(QStringLiteral("font"),
        family == QLatin1String("Adwaita Sans") ? QString() : family);
}

void UiUtil::setColors(const QVariantMap &c)
{
    if (c == m_colors)
        return;
    m_colors = c;
    m_htmlCache.clear(); // rendered with the old colors
    emit colorsChanged();
}

QString UiUtil::cachedHtml(const QString &key, const std::function<QString()> &render) const
{
    // Rendering a block (QTextDocument markdown + restyling, or syntax highlighting) is the expensive
    // part of showing a message, and a message is re-rendered on every streaming update and whenever
    // its delegate is re-created while scrolling. Unchanged blocks come from here.
    if (const auto it = m_htmlCache.constFind(key); it != m_htmlCache.constEnd())
        return it.value();
    if (m_htmlCache.size() >= 600)
        m_htmlCache.clear();
    const QString html = render();
    m_htmlCache.insert(key, html);
    return html;
}

QString UiUtil::c(const char *key, const char *fallback) const
{
    const QVariant v = m_colors.value(QLatin1String(key));
    if (!v.isValid())
        return QLatin1String(fallback);
    if (v.metaType().id() == QMetaType::QColor) {
        const QColor col = v.value<QColor>();
        return col.alpha() == 255 ? col.name() : col.name(QColor::HexArgb);
    }
    return v.toString();
}

// ---------------------------------------------------------------------------
// Markdown
// ---------------------------------------------------------------------------

QVariantList UiUtil::markdown(const QString &md) const
{
    QVariantList out;
    const QStringList lines = md.split(QLatin1Char('\n'));
    QStringList prose, code;
    bool inCode = false;
    QChar fenceCh;
    int fenceLen = 0;
    QString lang;

    auto flushProse = [&] {
        const QString p = prose.join(QLatin1Char('\n'));
        if (!p.trimmed().isEmpty())
            out << QVariantMap{{QStringLiteral("type"), QStringLiteral("md")},
                               {QStringLiteral("html"), cachedHtml(QStringLiteral("md\x1f") + p, [&] { return proseToHtml(p); })}};
        prose.clear();
    };
    auto flushCode = [&] {
        const QString src = code.join(QLatin1Char('\n'));
        out << QVariantMap{{QStringLiteral("type"), QStringLiteral("code")},
                           {QStringLiteral("code"), src},
                           {QStringLiteral("lang"), lang},
                           {QStringLiteral("html"), cachedHtml(QStringLiteral("code\x1f%1\x1f").arg(lang) + src, [&] { return highlight(src, lang); })}};
        code.clear();
    };

    static const QRegularExpression fenceRe(QStringLiteral("^ {0,3}(`{3,}|~{3,})\\s*([^`\\s]*)"));
    for (const QString &line : lines) {
        if (!inCode) {
            const auto m = fenceRe.match(line);
            if (m.hasMatch()) {
                flushProse();
                inCode = true;
                fenceCh = m.captured(1).at(0);
                fenceLen = int(m.captured(1).size());
                lang = m.captured(2);
                continue;
            }
            prose << line;
        } else {
            const QString t = line.trimmed();
            if (t.size() >= fenceLen && t.count(fenceCh) == t.size()) {
                flushCode();
                inCode = false;
                continue;
            }
            code << line;
        }
    }
    if (inCode)
        flushCode();
    else
        flushProse();
    return out;
}

QString UiUtil::markdownToHtml(const QString &md) const
{
    return proseToHtml(md);
}

QString UiUtil::proseToHtml(const QString &md) const
{
    const int basePx = m_colors.value(QStringLiteral("basePx"), 13).toInt();
    const QString sans = c("sans", "Adwaita Sans");
    const QString mono = c("mono", "Source Code Pro");
    const QColor text(c("text", "#ececef"));
    const QColor muted(c("muted", "#9a9da8"));
    const QColor link(c("link", "#8fa2ff"));
    const QColor codeFg(c("codeFg", "#e9b9a5"));
    const QColor codeBg(c("codeBg", "#1d1f26"));

    QTextDocument doc;
    QFont base(sans);
    base.setPixelSize(basePx);
    doc.setDefaultFont(base);
    doc.setDocumentMargin(0);
    doc.setMarkdown(md, QTextDocument::MarkdownDialectGitHub);

    struct Change {
        int pos;
        int len;
        QTextCharFormat fmt;
    };
    QList<Change> changes;

    const QTextBlock first = doc.begin();
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        QTextBlockFormat bf = b.blockFormat();
        const int level = bf.headingLevel();
        const bool codeBlock = bf.hasProperty(QTextFormat::BlockCodeFence) || bf.hasProperty(QTextFormat::BlockCodeLanguage);
        const bool quote = bf.intProperty(QTextFormat::BlockQuoteLevel) > 0;

        bf.setLineHeight(level ? 130 : 155, QTextBlockFormat::ProportionalHeight);
        if (level) {
            bf.setTopMargin(b == first ? 0 : 12);
            bf.setBottomMargin(4);
        } else if (b.textList()) {
            bf.setTopMargin(1);
            bf.setBottomMargin(1);
            const QTextBlock nx = b.next();
            if (!nx.isValid() || !nx.textList())
                bf.setBottomMargin(8);
        } else if (codeBlock) {
            bf.setBackground(codeBg);
            bf.setTopMargin(2);
            bf.setBottomMargin(8);
        } else {
            bf.setTopMargin(0);
            bf.setBottomMargin(8);
        }
        if (quote) {
            bf.setLeftMargin(12);
        }
        QTextCursor bc(b);
        bc.setBlockFormat(bf);

        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid())
                continue;
            QTextCharFormat cf = f.charFormat();
            bool touched = false;
            if (level) {
                cf.clearProperty(QTextFormat::FontSizeAdjustment);
                cf.clearProperty(QTextFormat::FontPointSize);
                static const int sizes[] = {0, 18, 16, 14, 13, 13, 13};
                cf.setProperty(QTextFormat::FontPixelSize, sizes[qBound(1, level, 6)] + (basePx - 13));
                cf.setFontWeight(QFont::DemiBold);
                cf.setForeground(text);
                touched = true;
            }
            if (cf.fontFixedPitch() || codeBlock) {
                cf.setFontFamilies(QStringList{mono});
                cf.clearProperty(QTextFormat::FontPointSize);
                cf.clearProperty(QTextFormat::FontSizeAdjustment);
                cf.setProperty(QTextFormat::FontPixelSize, basePx - 1);
                cf.setForeground(codeFg);
                if (!codeBlock)
                    cf.setBackground(codeBg);
                touched = true;
            }
            if (cf.isAnchor()) {
                cf.setForeground(link);
                cf.setFontUnderline(false);
                touched = true;
            }
            if (quote) {
                cf.setForeground(muted);
                touched = true;
            }
            if (touched)
                changes << Change{f.position(), f.length(), cf};
        }
    }
    for (const Change &ch : std::as_const(changes)) {
        QTextCursor cur(&doc);
        cur.setPosition(ch.pos);
        cur.setPosition(ch.pos + ch.len, QTextCursor::KeepAnchor);
        cur.setCharFormat(ch.fmt);
    }
    {
        QTextBlock last = doc.lastBlock();
        QTextBlockFormat lbf = last.blockFormat();
        lbf.setBottomMargin(0);
        QTextCursor lc(last);
        lc.setBlockFormat(lbf);
    }
    return doc.toHtml();
}

QString UiUtil::inlineHtml(const QString &text) const
{
    const QString mono = c("mono", "Source Code Pro");
    const QString codeFg = c("codeFg", "#e9b9a5");
    const QString codeBg = c("codeBg", "#1d1f26");
    const int basePx = m_colors.value(QStringLiteral("basePx"), 13).toInt();

    QString out;
    const QString s = esc(text);
    bool inCode = false;
    bool inBold = false;
    for (int i = 0; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if (ch == QLatin1Char('`')) {
            if (!inCode)
                out += QStringLiteral("<span style=\"font-family:'%1'; font-size:%2px; color:%3; background-color:%4\">&#8202;")
                           .arg(mono)
                           .arg(basePx - 1)
                           .arg(codeFg, codeBg);
            else
                out += QStringLiteral("&#8202;</span>");
            inCode = !inCode;
            continue;
        }
        if (!inCode && ch == QLatin1Char('*') && i + 1 < s.size() && s.at(i + 1) == QLatin1Char('*')) {
            out += inBold ? QStringLiteral("</b>") : QStringLiteral("<b>");
            inBold = !inBold;
            ++i;
            continue;
        }
        if (ch == QLatin1Char('\n')) {
            out += QStringLiteral("<br/>");
            continue;
        }
        out += ch;
    }
    if (inCode)
        out += QStringLiteral("</span>");
    if (inBold)
        out += QStringLiteral("</b>");
    return out;
}

// ---------------------------------------------------------------------------
// Syntax highlighting (deliberately small: keywords, strings, numbers,
// comments, calls, types, shell flags/variables, json keys, diffs).
// ---------------------------------------------------------------------------

namespace {
// Inline markdown (outside code spans) → plain text.
QString plainInline(QString s)
{
    static const QRegularExpression image(QStringLiteral("!\\[([^\\]]*)\\]\\([^)]*\\)"));
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]+)\\]\\(<?([^)\\s>]+)>?(?:\\s+\"[^\"]*\")?\\)"));
    static const QRegularExpression autolink(QStringLiteral("<((?:https?|mailto):[^>\\s]+)>"));
    static const QRegularExpression strong(QStringLiteral("(\\*\\*|__)(?=\\S)(.+?)(?<=\\S)\\1"));
    static const QRegularExpression em(QStringLiteral("(?<![\\w*])\\*(?=[^\\s*])(.+?)(?<=[^\\s*])\\*(?![\\w*])"
                                                      "|(?<![\\w_])_(?=[^\\s_])(.+?)(?<=[^\\s_])_(?![\\w_])"));
    static const QRegularExpression strike(QStringLiteral("~~(?=\\S)(.+?)(?<=\\S)~~"));
    // Escaped characters (\* \_ …) are literal: park them in the private-use area until the markup is gone.
    static const QString escapable = QStringLiteral("\\`*_{}[]()#+-.!>~|");
    constexpr char16_t parked = 0xF000;
    for (qsizetype i = 0; i + 1 < s.size(); ++i)
        if (s.at(i) == QLatin1Char('\\') && escapable.contains(s.at(i + 1)))
            s.replace(i, 2, QChar(char16_t(parked + s.at(i + 1).unicode())));
    s.replace(image, QStringLiteral("\\1"));
    QString out;
    qsizetype at = 0;
    for (auto it = link.globalMatch(s); it.hasNext();) {
        const auto m = it.next();
        const QString text = m.captured(1), url = m.captured(2);
        out += s.mid(at, m.capturedStart() - at) + (text == url ? url : QStringLiteral("%1 (%2)").arg(text, url));
        at = m.capturedEnd();
    }
    s = out + s.mid(at);
    s.replace(autolink, QStringLiteral("\\1"));
    s.replace(strong, QStringLiteral("\\2"));
    s.replace(em, QStringLiteral("\\1\\2"));
    s.replace(strike, QStringLiteral("\\1"));
    for (QChar &ch : s)
        if (ch.unicode() >= parked && ch.unicode() < parked + 0x80)
            ch = QChar(char16_t(ch.unicode() - parked));
    return s;
}
} // namespace

QString UiUtil::plainText(const QString &md) const
{
    static const QRegularExpression fence(QStringLiteral("^\\s{0,3}(```|~~~)"));
    static const QRegularExpression heading(QStringLiteral("^\\s{0,3}#{1,6}\\s+"));
    static const QRegularExpression headingEnd(QStringLiteral("\\s+#+\\s*$")); // "## Title ##"
    static const QRegularExpression rule(QStringLiteral("^\\s{0,3}([-*_=])(\\s*\\1){2,}\\s*$")); // --- *** ___ and setext underlines
    static const QRegularExpression quote(QStringLiteral("^\\s{0,3}(>\\s?)+"));
    static const QRegularExpression bullet(QStringLiteral("^(\\s*)[*+](\\s+)"));
    static const QRegularExpression span(QStringLiteral("(`+)(.+?)\\1"));
    QStringList out;
    QString openFence;
    for (QString line : md.split(QLatin1Char('\n'))) {
        if (const auto f = fence.match(line); f.hasMatch() && (openFence.isEmpty() || f.captured(1) == openFence)) {
            openFence = openFence.isEmpty() ? f.captured(1) : QString(); // the fence lines themselves go
            continue;
        }
        if (!openFence.isEmpty()) {
            out << line; // code: as is
            continue;
        }
        if (rule.match(line).hasMatch()) {
            if (!out.isEmpty() && !out.last().trimmed().isEmpty())
                out << QString();
            continue;
        }
        if (heading.match(line).hasMatch())
            line.remove(heading).remove(headingEnd);
        line.remove(quote);
        line.replace(bullet, QStringLiteral("\\1-\\2"));
        // Code spans keep their content verbatim; the rest loses its markup.
        QString plain;
        qsizetype at = 0;
        for (auto it = span.globalMatch(line); it.hasNext();) {
            const auto m = it.next();
            QString code = m.captured(2);
            if (code.size() > 2 && code.startsWith(QLatin1Char(' ')) && code.endsWith(QLatin1Char(' ')))
                code = code.mid(1, code.size() - 2);
            plain += plainInline(line.mid(at, m.capturedStart() - at)) + code;
            at = m.capturedEnd();
        }
        out << plain + plainInline(line.mid(at));
    }
    return out.join(QLatin1Char('\n')).trimmed();
}

QString UiUtil::highlight(const QString &codeIn, const QString &langIn) const
{
    const QString lang = normLang(langIn);
    const QString mono = c("mono", "Source Code Pro");
    const int basePx = m_colors.value(QStringLiteral("basePx"), 13).toInt();
    const QString fg = c("codeText", "#d7d9e0");
    const QString kwc = c("kw", "#c4a7ff");
    const QString strc = c("str", "#a6dba0");
    const QString numc = c("num", "#f5b77a");
    const QString comc = c("com", "#6b7080");
    const QString fnc = c("fn", "#7cc4ff");
    const QString typec = c("type", "#f0d47a");
    const QString propc = c("prop", "#8fd0ff");
    const QString varc = c("var", "#f29b9b");
    const QString addc = c("add", "#7ee2a8");
    const QString delc = c("del", "#ff8f8f");

    QString code = codeIn;
    code.replace(QLatin1Char('\t'), QLatin1String("    "));

    QString out;
    out.reserve(code.size() * 2);
    auto span = [&out](const QString &color, const QString &s, bool italic = false) {
        out += QLatin1String("<span style=\"color:") + color + (italic ? QLatin1String(";font-style:italic\">") : QLatin1String("\">"))
            + esc(s) + QLatin1String("</span>");
    };

    if (lang == u"diff") {
        const QStringList lines = code.split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i) {
            const QString &l = lines.at(i);
            if (l.startsWith(QLatin1String("+++")) || l.startsWith(QLatin1String("---")))
                span(comc, l);
            else if (l.startsWith(QLatin1Char('+')))
                span(addc, l);
            else if (l.startsWith(QLatin1Char('-')))
                span(delc, l);
            else if (l.startsWith(QLatin1String("@@")))
                span(fnc, l);
            else
                out += esc(l);
            if (i + 1 < lines.size())
                out += QLatin1Char('\n');
        }
    } else if (lang == u"text") {
        out = esc(code);
    } else {
        const bool hashCom = lang == u"py" || lang == u"sh" || lang == u"yaml" || lang == u"generic";
        const bool slashCom = lang == u"js" || lang == u"c" || lang == u"css" || lang == u"generic";
        const bool dashCom = lang == u"sql";
        const bool typed = lang == u"js" || lang == u"c" || lang == u"generic" || lang == u"py";
        const QSet<QString> &kw = lang == u"js"     ? kwJs()
                                  : lang == u"py"   ? kwPy()
                                  : lang == u"sh"   ? kwSh()
                                  : lang == u"c"    ? kwC()
                                  : lang == u"json" ? kwJson()
                                  : lang == u"sql"  ? kwSql()
                                  : lang == u"yaml" ? kwJson()
                                                    : kwGeneric();
        const int n = int(code.size());
        int i = 0;
        bool lineStart = true;
        while (i < n) {
            const QChar ch = code.at(i);
            if (ch == QLatin1Char('\n')) {
                out += QLatin1Char('\n');
                ++i;
                lineStart = true;
                continue;
            }
            if (ch.isSpace()) {
                out += ch;
                ++i;
                continue;
            }
            const QChar nx = i + 1 < n ? code.at(i + 1) : QChar();
            // comments
            if ((hashCom && ch == QLatin1Char('#') && (lang != u"sh" || i == 0 || code.at(i - 1).isSpace()))
                || (slashCom && ch == QLatin1Char('/') && nx == QLatin1Char('/'))
                || (dashCom && ch == QLatin1Char('-') && nx == QLatin1Char('-'))) {
                int j = int(code.indexOf(QLatin1Char('\n'), i));
                if (j < 0)
                    j = n;
                span(comc, code.mid(i, j - i), true);
                i = j;
                continue;
            }
            if (slashCom && ch == QLatin1Char('/') && nx == QLatin1Char('*')) {
                int j = int(code.indexOf(QLatin1String("*/"), i + 2));
                j = j < 0 ? n : j + 2;
                span(comc, code.mid(i, j - i), true);
                i = j;
                continue;
            }
            // strings
            if (ch == QLatin1Char('"') || (ch == QLatin1Char('\'') && lang != u"text")
                || (ch == QLatin1Char('`') && (lang == u"js" || lang == u"sh" || lang == u"c"))) {
                int j = i + 1;
                while (j < n && code.at(j) != ch) {
                    if (code.at(j) == QLatin1Char('\\'))
                        ++j;
                    else if (ch != QLatin1Char('`') && code.at(j) == QLatin1Char('\n'))
                        break;
                    ++j;
                }
                j = qMin(n, j + 1);
                int k = j;
                while (k < n && (code.at(k) == QLatin1Char(' ') || code.at(k) == QLatin1Char('\t')))
                    ++k;
                const bool isKey = (lang == u"json" || lang == u"yaml" || lang == u"js") && k < n && code.at(k) == QLatin1Char(':');
                span(isKey ? propc : strc, code.mid(i, j - i));
                i = j;
                lineStart = false;
                continue;
            }
            // numbers
            if (ch.isDigit() && (i == 0 || !(code.at(i - 1).isLetterOrNumber() || code.at(i - 1) == QLatin1Char('_')))) {
                int j = i + 1;
                while (j < n && (code.at(j).isLetterOrNumber() || code.at(j) == QLatin1Char('.') || code.at(j) == QLatin1Char('_')))
                    ++j;
                span(numc, code.mid(i, j - i));
                i = j;
                lineStart = false;
                continue;
            }
            if (lang == u"sh" && ch == QLatin1Char('$')) {
                int j = i + 1;
                if (j < n && code.at(j) == QLatin1Char('{')) {
                    const int e = int(code.indexOf(QLatin1Char('}'), j));
                    j = e < 0 ? n : e + 1;
                } else {
                    while (j < n && (code.at(j).isLetterOrNumber() || code.at(j) == QLatin1Char('_')))
                        ++j;
                }
                span(varc, code.mid(i, j - i));
                i = j;
                lineStart = false;
                continue;
            }
            if (lang == u"sh" && ch == QLatin1Char('-') && (i == 0 || code.at(i - 1).isSpace())
                && (nx.isLetter() || nx == QLatin1Char('-'))) {
                int j = i + 1;
                while (j < n && (code.at(j).isLetterOrNumber() || code.at(j) == QLatin1Char('-') || code.at(j) == QLatin1Char('_')))
                    ++j;
                span(propc, code.mid(i, j - i));
                i = j;
                lineStart = false;
                continue;
            }
            // identifiers
            if (ch.isLetter() || ch == QLatin1Char('_') || ch == QLatin1Char('@') || (ch == QLatin1Char('$') && lang == u"js")) {
                int j = i + 1;
                while (j < n) {
                    const QChar cj = code.at(j);
                    if (cj.isLetterOrNumber() || cj == QLatin1Char('_') || cj == QLatin1Char('$'))
                        ++j;
                    else if (lang == u"sh" && (cj == QLatin1Char('-') || cj == QLatin1Char('.') || cj == QLatin1Char('/')))
                        ++j;
                    else
                        break;
                }
                const QString w = code.mid(i, j - i);
                int k = j;
                while (k < n && code.at(k) == QLatin1Char(' '))
                    ++k;
                const QChar after = k < n ? code.at(k) : QChar();
                QString color;
                if (kw.contains(w) || (lang == u"sql" && kw.contains(w.toLower())))
                    color = kwc;
                else if (lang == u"sh" && lineStart)
                    color = fnc;
                else if (lang == u"yaml" && lineStart && after == QLatin1Char(':'))
                    color = propc;
                else if (lang == u"css" && after == QLatin1Char(':'))
                    color = propc;
                else if (after == QLatin1Char('(') && lang != u"sh")
                    color = fnc;
                else if (typed && w.size() > 1 && w.at(0).isUpper())
                    color = typec;
                if (color.isEmpty())
                    out += esc(w);
                else
                    span(color, w);
                i = j;
                lineStart = false;
                continue;
            }
            if (lang == u"sh" && (ch == QLatin1Char('|') || ch == QLatin1Char(';') || ch == QLatin1Char('&')))
                lineStart = true;
            else if (ch != QLatin1Char('(') && ch != QLatin1Char('{'))
                lineStart = false;
            out += esc(QString(ch));
            ++i;
        }
    }

    return QStringLiteral("<pre style=\"margin:0; white-space:pre-wrap; font-family:'%1'; font-size:%2px; color:%3\">")
               .arg(mono)
               .arg(basePx - 1)
               .arg(fg)
        + out + QStringLiteral("</pre>");
}

// ---------------------------------------------------------------------------

QVariantList UiUtil::diff(const QString &before, const QString &after) const
{
    QStringList a = before.isEmpty() ? QStringList() : before.split(QLatin1Char('\n'));
    QStringList b = after.isEmpty() ? QStringList() : after.split(QLatin1Char('\n'));
    if (!a.isEmpty() && a.last().isEmpty())
        a.removeLast();
    if (!b.isEmpty() && b.last().isEmpty())
        b.removeLast();
    const int n = int(a.size());
    const int m = int(b.size());
    QVariantList out;
    auto push = [&out](const char *t, const QString &s) {
        out << QVariantMap{{QStringLiteral("t"), QLatin1String(t)}, {QStringLiteral("text"), s}};
    };
    if (qint64(n) * m > 400000) {
        for (const QString &l : std::as_const(a))
            push("del", l);
        for (const QString &l : std::as_const(b))
            push("add", l);
        return out;
    }
    const int w = m + 1;
    std::vector<int> L(size_t(n + 1) * size_t(w), 0);
    for (int i = n - 1; i >= 0; --i)
        for (int j = m - 1; j >= 0; --j)
            L[size_t(i) * w + j] = a.at(i) == b.at(j) ? L[size_t(i + 1) * w + j + 1] + 1
                                                       : std::max(L[size_t(i + 1) * w + j], L[size_t(i) * w + j + 1]);
    int i = 0, j = 0;
    while (i < n && j < m) {
        if (a.at(i) == b.at(j)) {
            push("ctx", a.at(i));
            ++i;
            ++j;
        } else if (L[size_t(i + 1) * w + j] >= L[size_t(i) * w + j + 1]) {
            push("del", a.at(i++));
        } else {
            push("add", b.at(j++));
        }
    }
    while (i < n)
        push("del", a.at(i++));
    while (j < m)
        push("add", b.at(j++));
    return out;
}

int UiUtil::fuzzyScore(const QString &needle, const QString &haystack) const
{
    if (needle.isEmpty())
        return 0;
    const QString n = needle.toLower();
    const QString h = haystack.toLower();
    const int direct = int(h.indexOf(n));
    if (direct >= 0)
        return 1000 - direct * 4 - int(h.size() - n.size()) + (direct == 0 ? 200 : 0);
    int score = 0;
    int hi = 0;
    int prev = -2;
    for (const QChar ch : n) {
        if (ch.isSpace())
            continue;
        bool found = false;
        while (hi < h.size()) {
            if (h.at(hi) == ch) {
                found = true;
                score += 2;
                if (hi == prev + 1)
                    score += 5;
                if (hi == 0 || !h.at(hi - 1).isLetterOrNumber())
                    score += 6;
                prev = hi;
                ++hi;
                break;
            }
            ++hi;
        }
        if (!found)
            return -1;
    }
    return score - int(h.size()) / 8;
}

QString UiUtil::langForPath(const QString &path) const
{
    const QString ext = QFileInfo(path).suffix().toLower();
    const QString name = QFileInfo(path).fileName().toLower();
    if (name == u"makefile" || name == u"cmakelists.txt")
        return QStringLiteral("cmake");
    if (name == u"dockerfile")
        return QStringLiteral("dockerfile");
    if (ext == u"md" || ext == u"markdown")
        return QStringLiteral("markdown");
    if (ext.isEmpty())
        return QStringLiteral("text");
    return ext;
}

QString UiUtil::fileName(const QString &path) const
{
    return QFileInfo(path).fileName();
}

QString UiUtil::dirName(const QString &path) const
{
    return QFileInfo(path).path();
}

int UiUtil::lineCount(const QString &text) const
{
    if (text.isEmpty())
        return 0;
    int n = int(text.count(QLatin1Char('\n'))) + 1;
    if (text.endsWith(QLatin1Char('\n')))
        --n;
    return n;
}

QString UiUtil::firstLines(const QString &text, int n) const
{
    int pos = -1;
    for (int i = 0; i < n; ++i) {
        pos = int(text.indexOf(QLatin1Char('\n'), pos + 1));
        if (pos < 0)
            return text;
    }
    return text.left(pos);
}

QString UiUtil::escapeHtml(const QString &text) const
{
    return esc(text);
}

QUrl UiUtil::fileUrl(const QString &path) const
{
    return path.isEmpty() ? QUrl() : QUrl::fromLocalFile(path);
}

bool UiUtil::isWebLink(const QString &url) const
{
    const QUrl u(url, QUrl::StrictMode);
    const QString scheme = u.scheme().toLower();
    if (scheme == QLatin1String("mailto"))
        return u.isValid();
    return u.isValid() && !u.host().isEmpty() && (scheme == QLatin1String("https") || scheme == QLatin1String("http"));
}

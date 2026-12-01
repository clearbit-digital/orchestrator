#include "CodeParse.h"

#include <QDataStream>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace CodeParse {

// ---------------------------------------------------------------------------
// Languages
// ---------------------------------------------------------------------------

QString languageFor(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    const QString lower = name.toLower();
    if (lower == QLatin1String("cmakelists.txt"))
        return QStringLiteral("cmake");
    if (lower == QLatin1String("makefile") || lower == QLatin1String("gnumakefile"))
        return QStringLiteral("make");
    if (lower == QLatin1String("dockerfile"))
        return QStringLiteral("docker");
    const QString ext = QFileInfo(lower).suffix();
    static const QHash<QString, QString> byExt = {
        {QStringLiteral("c"), QStringLiteral("c")},           {QStringLiteral("h"), QStringLiteral("cpp")},
        {QStringLiteral("cc"), QStringLiteral("cpp")},        {QStringLiteral("cpp"), QStringLiteral("cpp")},
        {QStringLiteral("cxx"), QStringLiteral("cpp")},       {QStringLiteral("hh"), QStringLiteral("cpp")},
        {QStringLiteral("hpp"), QStringLiteral("cpp")},       {QStringLiteral("hxx"), QStringLiteral("cpp")},
        {QStringLiteral("ipp"), QStringLiteral("cpp")},       {QStringLiteral("m"), QStringLiteral("objc")},
        {QStringLiteral("mm"), QStringLiteral("objc")},       {QStringLiteral("java"), QStringLiteral("java")},
        {QStringLiteral("kt"), QStringLiteral("kotlin")},     {QStringLiteral("kts"), QStringLiteral("kotlin")},
        {QStringLiteral("cs"), QStringLiteral("csharp")},     {QStringLiteral("js"), QStringLiteral("js")},
        {QStringLiteral("mjs"), QStringLiteral("js")},        {QStringLiteral("cjs"), QStringLiteral("js")},
        {QStringLiteral("jsx"), QStringLiteral("js")},        {QStringLiteral("ts"), QStringLiteral("ts")},
        {QStringLiteral("tsx"), QStringLiteral("ts")},        {QStringLiteral("mts"), QStringLiteral("ts")},
        {QStringLiteral("cts"), QStringLiteral("ts")},        {QStringLiteral("vue"), QStringLiteral("js")},
        {QStringLiteral("svelte"), QStringLiteral("js")},     {QStringLiteral("go"), QStringLiteral("go")},
        {QStringLiteral("rs"), QStringLiteral("rust")},       {QStringLiteral("swift"), QStringLiteral("swift")},
        {QStringLiteral("php"), QStringLiteral("php")},       {QStringLiteral("dart"), QStringLiteral("dart")},
        {QStringLiteral("scala"), QStringLiteral("scala")},   {QStringLiteral("groovy"), QStringLiteral("java")},
        {QStringLiteral("gradle"), QStringLiteral("java")},   {QStringLiteral("qml"), QStringLiteral("qml")},
        {QStringLiteral("py"), QStringLiteral("python")},     {QStringLiteral("pyi"), QStringLiteral("python")},
        {QStringLiteral("rb"), QStringLiteral("ruby")},       {QStringLiteral("rake"), QStringLiteral("ruby")},
        {QStringLiteral("lua"), QStringLiteral("lua")},       {QStringLiteral("sh"), QStringLiteral("shell")},
        {QStringLiteral("bash"), QStringLiteral("shell")},    {QStringLiteral("zsh"), QStringLiteral("shell")},
        {QStringLiteral("fish"), QStringLiteral("shell")},    {QStringLiteral("cmake"), QStringLiteral("cmake")},
        {QStringLiteral("md"), QStringLiteral("markdown")},   {QStringLiteral("markdown"), QStringLiteral("markdown")},
        {QStringLiteral("mdx"), QStringLiteral("markdown")},  {QStringLiteral("css"), QStringLiteral("css")},
        {QStringLiteral("scss"), QStringLiteral("css")},      {QStringLiteral("less"), QStringLiteral("css")},
        {QStringLiteral("glsl"), QStringLiteral("c")},        {QStringLiteral("frag"), QStringLiteral("c")},
        {QStringLiteral("vert"), QStringLiteral("c")},        {QStringLiteral("proto"), QStringLiteral("proto")},
        {QStringLiteral("zig"), QStringLiteral("zig")},       {QStringLiteral("ex"), QStringLiteral("ruby")},
        {QStringLiteral("exs"), QStringLiteral("ruby")},      {QStringLiteral("jl"), QStringLiteral("ruby")},
        {QStringLiteral("r"), QStringLiteral("r")},           {QStringLiteral("pl"), QStringLiteral("perl")},
        {QStringLiteral("pm"), QStringLiteral("perl")},
    };
    return byExt.value(ext);
}

QString languageName(const QString &lang)
{
    static const QHash<QString, QString> names = {
        {QStringLiteral("c"), QStringLiteral("C")},          {QStringLiteral("cpp"), QStringLiteral("C++")},
        {QStringLiteral("objc"), QStringLiteral("Objective-C")}, {QStringLiteral("java"), QStringLiteral("Java")},
        {QStringLiteral("kotlin"), QStringLiteral("Kotlin")}, {QStringLiteral("csharp"), QStringLiteral("C#")},
        {QStringLiteral("js"), QStringLiteral("JavaScript")}, {QStringLiteral("ts"), QStringLiteral("TypeScript")},
        {QStringLiteral("go"), QStringLiteral("Go")},        {QStringLiteral("rust"), QStringLiteral("Rust")},
        {QStringLiteral("swift"), QStringLiteral("Swift")},  {QStringLiteral("php"), QStringLiteral("PHP")},
        {QStringLiteral("dart"), QStringLiteral("Dart")},    {QStringLiteral("scala"), QStringLiteral("Scala")},
        {QStringLiteral("qml"), QStringLiteral("QML")},      {QStringLiteral("python"), QStringLiteral("Python")},
        {QStringLiteral("ruby"), QStringLiteral("Ruby")},    {QStringLiteral("lua"), QStringLiteral("Lua")},
        {QStringLiteral("shell"), QStringLiteral("shell")},  {QStringLiteral("cmake"), QStringLiteral("CMake")},
        {QStringLiteral("make"), QStringLiteral("Makefile")}, {QStringLiteral("markdown"), QStringLiteral("Markdown")},
        {QStringLiteral("css"), QStringLiteral("CSS")},      {QStringLiteral("proto"), QStringLiteral("Protobuf")},
        {QStringLiteral("zig"), QStringLiteral("Zig")},      {QStringLiteral("r"), QStringLiteral("R")},
        {QStringLiteral("perl"), QStringLiteral("Perl")},    {QStringLiteral("docker"), QStringLiteral("Dockerfile")},
    };
    return names.value(lang, lang.isEmpty() ? QStringLiteral("text") : lang);
}

bool indexable(const QString &path)
{
    const QString lower = QFileInfo(path).fileName().toLower();
    if (!languageFor(path).isEmpty())
        return !lower.endsWith(QLatin1String(".min.js")) && !lower.endsWith(QLatin1String(".bundle.js"));
    static const QSet<QString> lockfiles = {
        QStringLiteral("package-lock.json"), QStringLiteral("yarn.lock"), QStringLiteral("pnpm-lock.yaml"), QStringLiteral("cargo.lock"),
        QStringLiteral("poetry.lock"), QStringLiteral("composer.lock"), QStringLiteral("gemfile.lock"), QStringLiteral("go.sum"),
        QStringLiteral("bun.lockb"), QStringLiteral("uv.lock"), QStringLiteral("flake.lock")};
    if (lockfiles.contains(lower))
        return false;
    static const QSet<QString> textExt = {
        QStringLiteral("txt"), QStringLiteral("json"), QStringLiteral("yaml"), QStringLiteral("yml"), QStringLiteral("toml"),
        QStringLiteral("ini"), QStringLiteral("cfg"), QStringLiteral("conf"), QStringLiteral("xml"), QStringLiteral("qrc"),
        QStringLiteral("html"), QStringLiteral("htm"), QStringLiteral("rst"), QStringLiteral("sql"), QStringLiteral("graphql"),
        QStringLiteral("gql"), QStringLiteral("env"), QStringLiteral("properties"), QStringLiteral("pro"), QStringLiteral("pri"),
        QStringLiteral("in"), QStringLiteral("mod")};
    const QString ext = QFileInfo(lower).suffix();
    if (textExt.contains(ext))
        return true;
    static const QSet<QString> bare = {QStringLiteral("license"), QStringLiteral("readme"), QStringLiteral("authors"),
                                       QStringLiteral("changelog"), QStringLiteral("contributing")};
    return bare.contains(lower);
}

static bool isBraceLang(const QString &l)
{
    static const QSet<QString> s = {QStringLiteral("c"), QStringLiteral("cpp"), QStringLiteral("objc"), QStringLiteral("java"),
                                    QStringLiteral("kotlin"), QStringLiteral("csharp"), QStringLiteral("js"), QStringLiteral("ts"),
                                    QStringLiteral("go"), QStringLiteral("rust"), QStringLiteral("swift"), QStringLiteral("php"),
                                    QStringLiteral("dart"), QStringLiteral("scala"), QStringLiteral("qml"), QStringLiteral("shell"),
                                    QStringLiteral("proto"), QStringLiteral("zig"), QStringLiteral("css"), QStringLiteral("r"),
                                    QStringLiteral("perl")};
    return s.contains(l);
}

static bool isCFamily(const QString &l) { return l == QLatin1String("c") || l == QLatin1String("cpp") || l == QLatin1String("objc"); }
static bool isJsLike(const QString &l) { return l == QLatin1String("js") || l == QLatin1String("ts") || l == QLatin1String("qml"); }
static bool hashComments(const QString &l)
{
    return l == QLatin1String("python") || l == QLatin1String("ruby") || l == QLatin1String("shell") || l == QLatin1String("cmake")
        || l == QLatin1String("make") || l == QLatin1String("r") || l == QLatin1String("perl") || l == QLatin1String("docker");
}

// ---------------------------------------------------------------------------
// Words, terms, keywords
// ---------------------------------------------------------------------------

static const QSet<QString> &keywords()
{
    static const QSet<QString> k = [] {
        QSet<QString> s;
        for (const char *w : {"if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto", "try",
                              "catch", "finally", "throw", "throws", "new", "delete", "this", "self", "super", "null", "nullptr", "true",
                              "false", "None", "True", "False", "nil", "void", "int", "char", "bool", "float", "double", "long", "short",
                              "unsigned", "signed", "auto", "const", "static", "extern", "inline", "virtual", "override", "final",
                              "public", "private", "protected", "class", "struct", "enum", "union", "namespace", "using", "typedef",
                              "template", "typename", "friend", "operator", "sizeof", "explicit", "mutable", "volatile", "register",
                              "constexpr", "noexcept", "import", "export", "from", "as", "def", "lambda", "pass", "yield", "async",
                              "await", "function", "var", "let", "in", "of", "is", "not", "and", "or", "with", "global", "nonlocal",
                              "assert", "raise", "except", "elif", "package", "interface", "extends", "implements", "instanceof",
                              "typeof", "fn", "impl", "trait", "pub", "mod", "use", "crate", "match", "loop", "mut", "ref", "func",
                              "go", "chan", "select", "defer", "map", "type", "range", "val", "fun", "object", "when", "property",
                              "signal", "readonly", "required", "alias", "end", "then", "local", "elseif", "until", "repeat",
                              "unless", "module", "begin", "rescue", "ensure", "yield", "qint64", "quint32", "size_t", "uint8_t",
                              "int64_t", "uint32_t", "uint64_t", "int32_t", "string", "number", "boolean", "any", "undefined",
                              "foreach", "emit", "slots", "signals", "Q_OBJECT", "Q_INVOKABLE", "Q_PROPERTY", "QStringLiteral",
                              "QLatin1String", "QLatin1Char", "fi", "esac", "done", "echo", "local", "set", "get"})
            s.insert(QString::fromLatin1(w));
        return s;
    }();
    return k;
}

static const QSet<QString> &stopwords()
{
    static const QSet<QString> s = [] {
        QSet<QString> r;
        for (const char *w : {"the", "a", "an", "and", "or", "of", "to", "in", "is", "it", "for", "on", "with", "as", "by", "at", "be",
                              "this", "that", "from", "are", "was", "were", "if", "else", "return", "const", "auto", "void", "int",
                              "bool", "true", "false", "null", "nullptr", "how", "does", "do", "where", "what", "which", "who", "why",
                              "when", "can", "could", "should", "would", "will", "i", "we", "you", "me", "my", "our", "your", "its",
                              "there", "here", "about", "into", "then", "than", "so", "not", "no", "but", "all", "any", "some", "get",
                              "set", "use", "used", "using", "code", "file", "files", "function", "find", "show", "work", "works",
                              "make", "made", "need", "needs", "want", "please", "also", "have", "has", "had", "been", "being",
                              "qstringliteral", "qlatin1string", "qlatin1char", "std", "self", "this", "new", "var", "let"})
            r.insert(QString::fromLatin1(w));
        return r;
    }();
    return s;
}

static QString stem(QString w)
{
    if (w.size() > 4 && w.endsWith(QLatin1String("ies")))
        return w.left(w.size() - 3) + QLatin1Char('y');
    if (w.size() > 4 && (w.endsWith(QLatin1String("ses")) || w.endsWith(QLatin1String("xes")) || w.endsWith(QLatin1String("ches"))
                         || w.endsWith(QLatin1String("shes"))))
        return w.left(w.size() - 2);
    if (w.size() > 3 && w.endsWith(QLatin1Char('s')) && !w.endsWith(QLatin1String("ss")) && !w.endsWith(QLatin1String("us"))
        && !w.endsWith(QLatin1String("is")))
        return w.left(w.size() - 1);
    return w;
}

static inline bool identStart(QChar c) { return c.isLetter() || c == QLatin1Char('_') || c == QLatin1Char('$'); }
static inline bool identChar(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$'); }

// Split one identifier-ish token into its camelCase / snake_case parts.
static void splitToken(QStringView tok, QStringList &out)
{
    QString whole = tok.toString().toLower();
    whole.remove(QLatin1Char('$'));
    QStringList parts;
    QString cur;
    for (qsizetype i = 0; i < tok.size(); ++i) {
        const QChar c = tok.at(i);
        if (c == QLatin1Char('_') || c == QLatin1Char('$') || c == QLatin1Char('-')) {
            if (!cur.isEmpty())
                parts << cur;
            cur.clear();
            continue;
        }
        if (!cur.isEmpty()) {
            const QChar prev = tok.at(i - 1);
            const bool lowerToUpper = prev.isLower() && c.isUpper();
            const bool acronymEnd = prev.isUpper() && c.isUpper() && i + 1 < tok.size() && tok.at(i + 1).isLower();
            const bool digitEdge = prev.isDigit() != c.isDigit();
            if (lowerToUpper || acronymEnd || digitEdge) {
                parts << cur;
                cur.clear();
            }
        }
        cur += c.toLower();
    }
    if (!cur.isEmpty())
        parts << cur;
    auto add = [&out](const QString &w) {
        if (w.size() < 2 || w.at(0).isDigit())
            return;
        out << stem(w);
    };
    if (parts.size() > 1)
        for (const QString &p : parts)
            add(p);
    add(whole);
}

QStringList words(const QString &text)
{
    QStringList out;
    const QChar *d = text.constData();
    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n;) {
        if (!identChar(d[i])) {
            ++i;
            continue;
        }
        qsizetype j = i;
        while (j < n && (identChar(d[j]) || (d[j] == QLatin1Char('-') && j + 1 < n && d[j + 1].isLetter() && j > i)))
            ++j;
        splitToken(QStringView(d + i, j - i), out);
        i = j;
    }
    return out;
}

QHash<QString, int> termCounts(QStringView text, int maxChars)
{
    QHash<QString, int> counts;
    const QString t = text.left(maxChars).toString();
    const QSet<QString> &stop = stopwords();
    for (const QString &w : words(t))
        if (!stop.contains(w))
            ++counts[w];
    return counts;
}

QStringList queryTerms(const QString &query)
{
    QStringList out;
    QSet<QString> seen;
    const QSet<QString> &stop = stopwords();
    for (const QString &w : words(query))
        if (!stop.contains(w) && !seen.contains(w)) {
            seen.insert(w);
            out << w;
        }
    return out;
}

// ---------------------------------------------------------------------------
// Line hashes and change ratios
// ---------------------------------------------------------------------------

QVector<quint32> lineHashes(QStringView text)
{
    QVector<quint32> out;
    qsizetype start = 0;
    const qsizetype n = text.size();
    QString norm;
    for (qsizetype i = 0; i <= n; ++i) {
        if (i < n && text.at(i) != QLatin1Char('\n'))
            continue;
        norm.clear();
        bool word = false;
        for (qsizetype k = start; k < i; ++k)
            if (!text.at(k).isSpace()) {
                norm += text.at(k);
                word = word || text.at(k).isLetterOrNumber();
            }
        // lines of only punctuation ("{", "});") say nothing about how much a file changed
        if (word)
            out << quint32(qHash(norm, 0x5eed));
        start = i + 1;
    }
    return out;
}

static void diffCounts(const QVector<quint32> &before, const QVector<quint32> &after, int &removed, int &added)
{
    QHash<quint32, int> count;
    for (quint32 h : before)
        ++count[h];
    int common = 0;
    for (quint32 h : after) {
        auto it = count.find(h);
        if (it != count.end() && it.value() > 0) {
            --it.value();
            ++common;
        }
    }
    removed = int(before.size()) - common;
    added = int(after.size()) - common;
}

double changeRatio(const QVector<quint32> &before, const QVector<quint32> &after)
{
    if (before.isEmpty() && after.isEmpty())
        return 0;
    int removed = 0, added = 0;
    diffCounts(before, after, removed, added);
    return double(std::max(removed, added)) / double(std::max(before.size(), after.size()));
}

int changedLines(const QVector<quint32> &before, const QVector<quint32> &after)
{
    int removed = 0, added = 0;
    diffCounts(before, after, removed, added);
    return removed + added;
}

// ---------------------------------------------------------------------------
// Stripping comments and strings (same length, newlines kept)
// ---------------------------------------------------------------------------

static QString strip(const QString &text, const QString &lang)
{
    QString s = text;
    QChar *d = s.data();
    const qsizetype n = s.size();
    const bool cLike = lang != QLatin1String("python") && !hashComments(lang) && lang != QLatin1String("lua")
                       && lang != QLatin1String("markdown");
    const bool hashes = hashComments(lang) || lang == QLatin1String("php");
    const bool jsLike = isJsLike(lang);
    const bool cFamily = isCFamily(lang);
    auto blank = [&](qsizetype from, qsizetype to) {
        for (qsizetype k = from; k < to && k < n; ++k)
            if (d[k] != QLatin1Char('\n'))
                d[k] = QLatin1Char(' ');
    };
    auto lineEnd = [&](qsizetype from) {
        qsizetype k = from;
        while (k < n && d[k] != QLatin1Char('\n'))
            ++k;
        return k;
    };
    QChar prevSignificant = QLatin1Char('\n');
    bool lineStart = true;
    for (qsizetype i = 0; i < n;) {
        const QChar c = d[i];
        if (c == QLatin1Char('\n')) {
            lineStart = true;
            ++i;
            continue;
        }
        // C preprocessor lines: kept out of the brace scan (a #define may hold unbalanced braces).
        if (cFamily && lineStart && c == QLatin1Char('#')) {
            qsizetype e = i;
            for (;;) {
                e = lineEnd(e);
                qsizetype back = e - 1;
                while (back > i && (d[back] == QLatin1Char(' ') || d[back] == QLatin1Char('\t') || d[back] == QLatin1Char('\r')))
                    --back;
                if (back > i && d[back] == QLatin1Char('\\') && e < n) {
                    ++e;
                    continue;
                }
                break;
            }
            blank(i, e);
            i = e;
            continue;
        }
        if (!c.isSpace())
            lineStart = false;
        if (cLike && c == QLatin1Char('/') && i + 1 < n && d[i + 1] == QLatin1Char('/')) {
            const qsizetype e = lineEnd(i);
            blank(i, e);
            i = e;
            continue;
        }
        if ((cLike || lang == QLatin1String("css")) && c == QLatin1Char('/') && i + 1 < n && d[i + 1] == QLatin1Char('*')) {
            qsizetype e = s.indexOf(QLatin1String("*/"), i + 2);
            e = e < 0 ? n : e + 2;
            blank(i, e);
            i = e;
            continue;
        }
        if (hashes && c == QLatin1Char('#')) {
            const bool word = i == 0 || d[i - 1].isSpace() || lang != QLatin1String("shell");
            const bool shellSpecial = lang == QLatin1String("shell") && i > 0 && (d[i - 1] == QLatin1Char('$') || d[i - 1] == QLatin1Char('{'));
            if (word && !shellSpecial) {
                const qsizetype e = lineEnd(i);
                blank(i, e);
                i = e;
                continue;
            }
        }
        if (lang == QLatin1String("lua") && c == QLatin1Char('-') && i + 1 < n && d[i + 1] == QLatin1Char('-')) {
            qsizetype e;
            if (i + 3 < n && d[i + 2] == QLatin1Char('[') && d[i + 3] == QLatin1Char('[')) {
                e = s.indexOf(QLatin1String("]]"), i + 4);
                e = e < 0 ? n : e + 2;
            } else {
                e = lineEnd(i);
            }
            blank(i, e);
            i = e;
            continue;
        }
        // Python / Kotlin / Swift / Scala / Java triple-quoted strings.
        if ((c == QLatin1Char('"') || (c == QLatin1Char('\'') && lang == QLatin1String("python"))) && i + 2 < n && d[i + 1] == c
            && d[i + 2] == c) {
            const QString q = QString(3, c);
            qsizetype e = s.indexOf(q, i + 3);
            e = e < 0 ? n : e + 3;
            blank(i, e);
            i = e;
            continue;
        }
        // C++ raw string R"delim( … )delim"
        if (cFamily && c == QLatin1Char('R') && i + 1 < n && d[i + 1] == QLatin1Char('"') && (i == 0 || !identChar(d[i - 1]))) {
            const qsizetype open = s.indexOf(QLatin1Char('('), i + 2);
            if (open > 0 && open - i < 20) {
                const QString delim = QLatin1Char(')') + s.mid(i + 2, open - i - 2) + QLatin1Char('"');
                qsizetype e = s.indexOf(delim, open);
                e = e < 0 ? n : e + delim.size();
                blank(i, e);
                i = e;
                continue;
            }
        }
        // JS template literals and Go raw strings span lines.
        if (c == QLatin1Char('`') && (jsLike || lang == QLatin1String("go") || lang == QLatin1String("shell"))) {
            qsizetype e = i + 1;
            while (e < n && d[e] != QLatin1Char('`')) {
                if (d[e] == QLatin1Char('\\') && lang != QLatin1String("go"))
                    ++e;
                ++e;
            }
            blank(i, std::min(n, e + 1));
            i = std::min(n, e + 1);
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            // A string must close on its line; an unmatched quote (Rust lifetimes, English apostrophes in
            // shell heredocs) is left alone.
            qsizetype e = i + 1;
            bool closed = false;
            while (e < n && d[e] != QLatin1Char('\n')) {
                if (d[e] == QLatin1Char('\\')) {
                    e += 2;
                    continue;
                }
                if (d[e] == c) {
                    closed = true;
                    break;
                }
                ++e;
            }
            if (closed && c == QLatin1Char('\'') && lang == QLatin1String("rust") && e - i > 4 && d[i + 1] != QLatin1Char('\\'))
                closed = false; // 'a … ' across a line: a lifetime, not a char
            if (closed) {
                blank(i, e + 1);
                i = e + 1;
                prevSignificant = QLatin1Char('"');
                continue;
            }
        }
        // JS regex literal: a '/' where an operand may start.
        if (jsLike && c == QLatin1Char('/') && i + 1 < n && d[i + 1] != QLatin1Char('/') && d[i + 1] != QLatin1Char('*')
            && QStringLiteral("(,=:[!&|?{};\n").contains(prevSignificant)) {
            qsizetype e = i + 1;
            bool inClass = false, closed = false;
            while (e < n && d[e] != QLatin1Char('\n')) {
                if (d[e] == QLatin1Char('\\')) {
                    e += 2;
                    continue;
                }
                if (d[e] == QLatin1Char('['))
                    inClass = true;
                else if (d[e] == QLatin1Char(']'))
                    inClass = false;
                else if (d[e] == QLatin1Char('/') && !inClass) {
                    closed = true;
                    break;
                }
                ++e;
            }
            if (closed) {
                blank(i + 1, e);
                i = e + 1;
                prevSignificant = QLatin1Char('/');
                continue;
            }
        }
        if (!c.isSpace())
            prevSignificant = c;
        ++i;
    }
    return s;
}

// ---------------------------------------------------------------------------
// Brace languages
// ---------------------------------------------------------------------------

namespace {

enum class ScopeKind { File, Namespace, Class, Function, Block, Object, Init };

struct Scope {
    ScopeKind kind = ScopeKind::File;
    int sym = -1;
    int outerNest = 0;
    int startLine = 0; // QML objects: where the object starts (an id: line names it later)
    qsizetype resumeHeader = -1; // braces inside ( … ) and C++ member initialisers: the statement goes on after them
    QString section;   // C++ class: "signals" after a signals: label
    QString className;
};

struct Classified {
    ScopeKind scope = ScopeKind::Block;
    QString kind, name, qualified;
    bool init = false; // a C++ constructor's member-initialiser brace
};

const QSet<QString> &controlWords()
{
    static const QSet<QString> s = [] {
        QSet<QString> r;
        for (const char *w : {"if", "for", "while", "switch", "catch", "else", "do", "try", "return", "foreach", "Q_FOREACH",
                              "forever", "synchronized", "using", "lock", "when", "match", "unless", "until", "with", "elif",
                              "guard", "defer", "case", "sizeof", "new", "throw", "await", "yield", "typeof", "delete",
                              "static_assert", "alignas", "alignof", "decltype", "__attribute__", "__declspec", "noexcept",
                              "requires", "assert", "emit", "Q_EMIT", "loop", "unsafe", "select", "go", "in", "is", "as",
                              "and", "or", "not", "where"})
            r.insert(QString::fromLatin1(w));
        return r;
    }();
    return s;
}

bool isMacroName(const QString &n)
{
    if (n.size() < 3)
        return false;
    for (const QChar c : n)
        if (!(c.isUpper() || c.isDigit() || c == QLatin1Char('_')))
            return false;
    return true;
}

// The identifier (with :: / . qualifiers, ~, operator…) that ends right before position `end` in `h`.
QString identBefore(const QString &h, qsizetype end, qsizetype *startOut = nullptr)
{
    qsizetype e = end;
    while (e > 0 && h.at(e - 1).isSpace())
        --e;
    // operator overloads: "operator==", "operator()"
    static const QRegularExpression opRe(QStringLiteral("operator\\s*(\\(\\)|\\[\\]|[^\\sA-Za-z0-9_(]+|\\s+[A-Za-z_][\\w:<>*& ]*)\\s*$"));
    const QRegularExpressionMatch om = opRe.match(h.left(e));
    if (om.hasMatch()) {
        qsizetype s = om.capturedStart();
        while (s >= 2 && h.at(s - 1) == QLatin1Char(':') && h.at(s - 2) == QLatin1Char(':')) {
            qsizetype k = s - 2;
            while (k > 0 && identChar(h.at(k - 1)))
                --k;
            s = k;
        }
        if (startOut)
            *startOut = s;
        return h.mid(s, e - s).simplified().remove(QLatin1Char(' '));
    }
    qsizetype s = e;
    for (;;) {
        while (s > 0 && identChar(h.at(s - 1)))
            --s;
        if (s > 0 && h.at(s - 1) == QLatin1Char('~'))
            --s;
        if (s >= 2 && h.at(s - 1) == QLatin1Char(':') && h.at(s - 2) == QLatin1Char(':') && s - 2 > 0 && identChar(h.at(s - 3))) {
            s -= 2;
            continue;
        }
        // Foo<T>::bar
        if (s >= 3 && h.at(s - 1) == QLatin1Char(':') && h.at(s - 2) == QLatin1Char(':') && h.at(s - 3) == QLatin1Char('>')) {
            int depth = 0;
            qsizetype k = s - 3;
            for (; k >= 0; --k) {
                if (h.at(k) == QLatin1Char('>'))
                    ++depth;
                else if (h.at(k) == QLatin1Char('<') && --depth == 0)
                    break;
            }
            if (k > 0 && identChar(h.at(k - 1))) {
                s = k;
                continue;
            }
        }
        break;
    }
    if (startOut)
        *startOut = s;
    QString id = h.mid(s, e - s);
    if (id.isEmpty() || !(identStart(id.at(0)) || id.at(0) == QLatin1Char('~')))
        return {};
    return id;
}

QString bareName(const QString &q)
{
    QString n = q;
    const qsizetype k = n.lastIndexOf(QLatin1String("::"));
    if (k >= 0 && !n.mid(k + 2).isEmpty())
        n = n.mid(k + 2);
    n.remove(QRegularExpression(QStringLiteral("<.*>$")));
    return n;
}

// Find the function name in a header: the first top-level ( … ) group (outside <…> generics) that an
// identifier precedes — skipping annotations, macros and Go receivers.
struct FnMatch {
    QString name;
    qsizetype nameStart = -1;
    qsizetype parenOpen = -1, parenClose = -1;
    QString receiver; // Go
};

FnMatch findFunction(const QString &h, const QString &lang)
{
    FnMatch m;
    int angle = 0, paren = 0;
    qsizetype groupOpen = -1;
    for (qsizetype i = 0; i < h.size(); ++i) {
        const QChar c = h.at(i);
        if (c == QLatin1Char('<') && paren == 0) {
            // generic brackets follow an identifier (or "template"); comparison operators are rare in headers
            qsizetype k = i;
            while (k > 0 && h.at(k - 1).isSpace())
                --k;
            if (k > 0 && (identChar(h.at(k - 1)) || h.at(k - 1) == QLatin1Char('>')))
                ++angle;
            continue;
        }
        if (c == QLatin1Char('>') && paren == 0 && angle > 0 && !(i > 0 && h.at(i - 1) == QLatin1Char('-'))) {
            --angle;
            continue;
        }
        if (angle > 0)
            continue;
        if (c == QLatin1Char('(')) {
            if (paren++ == 0)
                groupOpen = i;
            continue;
        }
        if (c == QLatin1Char(')') && paren > 0) {
            if (--paren != 0)
                continue;
            qsizetype nameStart = -1;
            const QString id = identBefore(h, groupOpen, &nameStart);
            const QString bare = bareName(id);
            // annotation @Foo(…)
            const bool annotation = nameStart > 0 && h.at(nameStart - 1) == QLatin1Char('@');
            if (id.isEmpty() || annotation || (isMacroName(bare) && !id.contains(QLatin1String("::"))))
                continue;
            if (id == QLatin1String("func") && lang == QLatin1String("go")) {
                m.receiver = h.mid(groupOpen + 1, i - groupOpen - 1).simplified();
                continue;
            }
            // keywords before a group: Rust pub(crate), anonymous function( / func( / fn(
            if (bare == QLatin1String("pub") || bare == QLatin1String("function") || bare == QLatin1String("func")
                || bare == QLatin1String("fn") || bare == QLatin1String("fun") || bare == QLatin1String("async"))
                continue;
            m.name = id;
            m.nameStart = nameStart;
            m.parenOpen = groupOpen;
            m.parenClose = i;
            return m;
        }
    }
    return m;
}

// '=' at the top level of a header (not ==, <=, >=, !=, =>, and not after "operator").
qsizetype topLevelAssign(const QString &h)
{
    int paren = 0, angle = 0;
    for (qsizetype i = 0; i < h.size(); ++i) {
        const QChar c = h.at(i);
        if (c == QLatin1Char('(') || c == QLatin1Char('['))
            ++paren;
        else if ((c == QLatin1Char(')') || c == QLatin1Char(']')) && paren > 0)
            --paren;
        else if (c == QLatin1Char('<') && i > 0 && identChar(h.at(i - 1)))
            ++angle;
        else if (c == QLatin1Char('>') && angle > 0 && h.at(i - 1) != QLatin1Char('='))
            --angle;
        else if (c == QLatin1Char('=') && paren == 0) {
            const QChar prev = i > 0 ? h.at(i - 1) : QChar();
            const QChar next = i + 1 < h.size() ? h.at(i + 1) : QChar();
            if (next == QLatin1Char('=') || next == QLatin1Char('>') || prev == QLatin1Char('=') || prev == QLatin1Char('!')
                || prev == QLatin1Char('<') || prev == QLatin1Char('>') || prev == QLatin1Char('+') || prev == QLatin1Char('-')
                || prev == QLatin1Char('*') || prev == QLatin1Char('/') || prev == QLatin1Char('|') || prev == QLatin1Char('&'))
                continue;
            if (h.left(i).trimmed().endsWith(QLatin1String("operator")))
                continue;
            return i;
        }
    }
    return -1;
}

QString firstWord(const QString &h)
{
    qsizetype i = 0;
    while (i < h.size() && !identStart(h.at(i)))
        ++i;
    qsizetype j = i;
    while (j < h.size() && identChar(h.at(j)))
        ++j;
    return h.mid(i, j - i);
}

// Strip C++ access labels (recording the last one), templates, attributes and annotations from a header.
QString cleanHeader(QString h, const QString &lang, Scope *scope)
{
    if (isCFamily(lang) || lang == QLatin1String("csharp")) {
        static const QRegularExpression access(QStringLiteral(
            "(?:^|[\\s;])(public|private|protected|signals|Q_SIGNALS|public\\s+slots|private\\s+slots|protected\\s+slots|"
            "public\\s+Q_SLOTS|private\\s+Q_SLOTS|protected\\s+Q_SLOTS|slots|Q_SLOTS|internal)\\s*:(?!:)"));
        QRegularExpressionMatchIterator it = access.globalMatch(h);
        QRegularExpressionMatch last;
        while (it.hasNext())
            last = it.next();
        if (last.hasMatch()) {
            if (scope) {
                const QString label = last.captured(1);
                scope->section = label.contains(QLatin1String("signals"), Qt::CaseInsensitive) || label == QLatin1String("Q_SIGNALS")
                                     ? QStringLiteral("signals") : QString();
            }
            h = h.mid(last.capturedEnd());
        }
        static const QRegularExpression tmpl(QStringLiteral("^\\s*template\\s*<"));
        if (tmpl.match(h).hasMatch()) {
            const qsizetype open = h.indexOf(QLatin1Char('<'));
            int depth = 0;
            for (qsizetype k = open; k < h.size(); ++k) {
                if (h.at(k) == QLatin1Char('<'))
                    ++depth;
                else if (h.at(k) == QLatin1Char('>') && --depth == 0) {
                    h = h.mid(k + 1);
                    break;
                }
            }
        }
        static const QRegularExpression attr(QStringLiteral("\\[\\[[^\\]]*\\]\\]"));
        h.remove(attr);
    }
    // Leading Qt / export macros without parentheses (Q_OBJECT, QML_ELEMENT …) and macro calls (QML_UNCREATABLE("…")).
    static const QRegularExpression leadingMacro(QStringLiteral("^\\s*(?:[A-Z][A-Z0-9_]{2,}(?:\\s*\\([^()]*\\))?\\s+)+(?=[A-Za-z_~])"));
    if (isCFamily(lang))
        h.remove(leadingMacro);
    // Annotations / decorators (@Override, @GetMapping("/x"))
    if (!isCFamily(lang)) {
        static const QRegularExpression ann(QStringLiteral("@[A-Za-z_][\\w.]*(\\([^()]*\\))?"));
        h.remove(ann);
    }
    return h;
}

Classified classify(const QString &rawHeader, Scope &scope, const QString &lang, bool headerFile, const QString &fileBase)
{
    Classified r;
    QString h = cleanHeader(rawHeader, lang, &scope);
    const QString simple = h.simplified();
    if (simple.isEmpty())
        return r;
    const QString fw = firstWord(simple);

    if (lang == QLatin1String("qml")) {
        static const QRegularExpression fn(QStringLiteral("^(?:async\\s+)?function\\s+([A-Za-z_$][\\w$]*)"));
        const QRegularExpressionMatch fm = fn.match(simple);
        if (fm.hasMatch()) {
            r.scope = ScopeKind::Function;
            r.kind = QStringLiteral("function");
            r.name = r.qualified = fm.captured(1);
            return r;
        }
        static const QRegularExpression comp(QStringLiteral("^component\\s+([A-Za-z_]\\w*)\\s*:\\s*([\\w.]+)$"));
        const QRegularExpressionMatch cm = comp.match(simple);
        if (cm.hasMatch()) {
            r.scope = ScopeKind::Object;
            r.kind = QStringLiteral("component");
            r.name = r.qualified = cm.captured(1);
            return r;
        }
        // last top-level segment after ':' '[' ','
        qsizetype cut = -1;
        int paren = 0;
        for (qsizetype i = 0; i < simple.size(); ++i) {
            const QChar c = simple.at(i);
            if (c == QLatin1Char('('))
                ++paren;
            else if (c == QLatin1Char(')') && paren > 0)
                --paren;
            else if (paren == 0 && (c == QLatin1Char(':') || c == QLatin1Char('[') || c == QLatin1Char(',')))
                cut = i;
        }
        const QString seg = simple.mid(cut + 1).trimmed();
        static const QRegularExpression type(QStringLiteral("^[A-Z][\\w.]*(\\s+on\\s+[\\w.]+)?$"));
        if (type.match(seg).hasMatch()) {
            r.scope = ScopeKind::Object;
            if (scope.kind == ScopeKind::File) {
                r.kind = QStringLiteral("component");
                r.name = r.qualified = fileBase;
            }
            return r;
        }
        return r; // handler / JS block
    }

    // ---- containers -------------------------------------------------------------------------------
    static const QRegularExpression goType(QStringLiteral("^type\\s+([A-Za-z_]\\w*)(?:\\[[^\\]]*\\])?\\s+(struct|interface)\\b"));
    if (lang == QLatin1String("go")) {
        const QRegularExpressionMatch gm = goType.match(simple);
        if (gm.hasMatch()) {
            r.scope = ScopeKind::Class;
            r.kind = gm.captured(2);
            r.name = r.qualified = gm.captured(1);
            return r;
        }
    }
    const qsizetype assign = topLevelAssign(simple);
    const bool defScope = scope.kind == ScopeKind::File || scope.kind == ScopeKind::Namespace || scope.kind == ScopeKind::Class;
    static const QRegularExpression container(QStringLiteral(
        "(?:^|[\\s(])(class|struct|union|interface|enum(?:\\s+class|\\s+struct)?|namespace|trait|impl|protocol|extension|record|"
        "object|module|mod)\\b\\s*(.*)$"));
    const QRegularExpressionMatch cm = defScope ? container.match(assign >= 0 ? simple.left(assign) : simple) : QRegularExpressionMatch();
    // C: "struct winsize ws {…}" declares a variable of that type, it doesn't define one.
    static const QRegularExpression varOfType(QStringLiteral("^([A-Za-z_]\\w*)\\s+\\**\\s*([A-Za-z_]\\w*)\\s*(\\[[^\\]]*\\])?$"));
    const QRegularExpressionMatch vm = cm.hasMatch() && isCFamily(lang) ? varOfType.match(cm.captured(2).trimmed()) : QRegularExpressionMatch();
    const bool variable = vm.hasMatch() && !isMacroName(vm.captured(1)) && vm.captured(2) != QLatin1String("final");
    if (cm.hasMatch() && !variable
        && !(lang == QLatin1String("ts") && cm.captured(1) == QLatin1String("module") && simple.contains(QLatin1Char('"')))) {
        const QString kw = cm.captured(1).section(QLatin1Char(' '), 0, 0);
        QString rest = cm.captured(2);
        // Not a definition if a parenthesised call came first ("foo(struct x) {") — unless Kotlin/Scala class params.
        const qsizetype kwPos = cm.capturedStart(1);
        const QString before = simple.left(kwPos);
        const bool callBefore = before.contains(QLatin1Char('(')) && !before.trimmed().endsWith(QLatin1Char('('));
        if (!callBefore) {
            if (kw == QLatin1String("impl")) {
                rest.remove(QRegularExpression(QStringLiteral("^<[^>]*>\\s*")));
                const qsizetype forPos = rest.indexOf(QLatin1String(" for "));
                if (forPos >= 0)
                    rest = rest.mid(forPos + 5);
            }
            // Skip export macros: "class Q_CORE_EXPORT Foo"
            static const QRegularExpression ident(QStringLiteral("([A-Za-z_$][\\w$]*(?:(?:::|\\.)[A-Za-z_$][\\w$]*)*)"));
            QRegularExpressionMatchIterator it = ident.globalMatch(rest);
            QString name;
            while (it.hasNext()) {
                const QString cand = it.next().captured(1);
                if (isMacroName(cand) && it.hasNext())
                    continue;
                if (cand == QLatin1String("final") || cand == QLatin1String("sealed") || cand == QLatin1String("abstract")
                    || cand == QLatin1String("data") || cand == QLatin1String("open"))
                    continue;
                name = cand;
                break;
            }
            const bool ns = kw == QLatin1String("namespace") || kw == QLatin1String("module") || kw == QLatin1String("mod");
            r.scope = ns ? ScopeKind::Namespace : ScopeKind::Class;
            if (!name.isEmpty()) {
                r.kind = kw == QLatin1String("mod") || kw == QLatin1String("module") ? QStringLiteral("namespace") : kw;
                if (r.kind == QLatin1String("protocol") || r.kind == QLatin1String("trait"))
                    r.kind = QStringLiteral("interface");
                if (r.kind == QLatin1String("extension") || r.kind == QLatin1String("record") || r.kind == QLatin1String("object"))
                    r.kind = QStringLiteral("class");
                r.name = bareName(name.section(QLatin1Char('.'), -1));
                r.qualified = name;
            }
            return r;
        }
    }
    if (isCFamily(lang) && (fw == QLatin1String("extern") || simple == QLatin1String("extern"))) {
        r.scope = ScopeKind::Namespace;
        return r;
    }
    if (controlWords().contains(fw))
        return r;

    // ---- assignments: JS arrow functions, C++ lambdas, function expressions ---------------------------
    if (assign >= 0) {
        const QString rhs = simple.mid(assign + 1).trimmed();
        const bool arrow = isJsLike(lang) && rhs.contains(QLatin1String("=>"));
        const bool fnExpr = (isJsLike(lang) || lang == QLatin1String("php")) && rhs.startsWith(QLatin1String("function"));
        const bool lambda = isCFamily(lang) && rhs.startsWith(QLatin1Char('['));
        // JS: named inner functions ("const send = obj => {") inside a function count too.
        static const QRegularExpression jsDecl(QStringLiteral("^(?:export\\s+)?(?:const|let|var)\\s"));
        const bool jsLocal = (arrow || fnExpr) && scope.kind == ScopeKind::Function && jsDecl.match(simple).hasMatch();
        if ((arrow || fnExpr || lambda) && (defScope || jsLocal)) {
            const QString id = identBefore(simple, assign);
            if (!id.isEmpty() && !controlWords().contains(id)) {
                r.scope = ScopeKind::Function;
                r.kind = scope.kind == ScopeKind::Class ? QStringLiteral("method") : QStringLiteral("function");
                r.name = bareName(id.section(QLatin1Char('.'), -1));
                r.qualified = id;
                return r;
            }
        }
        return r;
    }

    // ---- named function keyword (JS function, PHP, shell "function name {") ---------------------------
    static const QRegularExpression fnKw(QStringLiteral("(?:^|\\s)function\\s*\\*?\\s*([A-Za-z_$][\\w$]*)"));
    const QRegularExpressionMatch fk = fnKw.match(simple);
    if (fk.hasMatch() && (isJsLike(lang) || lang == QLatin1String("php") || lang == QLatin1String("shell"))) {
        r.scope = ScopeKind::Function;
        r.kind = scope.kind == ScopeKind::Class ? QStringLiteral("method") : QStringLiteral("function");
        r.name = r.qualified = fk.captured(1);
        return r;
    }
    // export default function (…) { … }: the module's main function
    static const QRegularExpression anonDefault(QStringLiteral("^export\\s+default\\s+(?:async\\s+)?function\\s*\\*?\\s*\\("));
    if (isJsLike(lang) && scope.kind == ScopeKind::File && anonDefault.match(simple).hasMatch()) {
        r.scope = ScopeKind::Function;
        r.kind = QStringLiteral("function");
        r.name = r.qualified = QStringLiteral("default");
        return r;
    }

    const bool kwFunction = fw == QLatin1String("func") || fw == QLatin1String("fn") || fw == QLatin1String("fun")
                            || simple.contains(QRegularExpression(QStringLiteral("(^|\\s)(fn|fun|func)\\s")));
    if (!defScope && !kwFunction)
        return r;

    const FnMatch fm = findFunction(simple, lang);
    if (!fm.name.isEmpty()) {
        const QString bare = bareName(fm.name);
        if (controlWords().contains(bare))
            return r;
        // C++ constructor member initialisers: "Foo::Foo(int a) : m_a(a), m_b{b} {"
        const QString after = simple.mid(fm.parenClose + 1);
        static const QRegularExpression ctorInit(QStringLiteral("^\\s*(?:noexcept\\s*)?:(?!:)\\s*[A-Za-z_]"));
        if (isCFamily(lang) && ctorInit.match(after).hasMatch()) {
            const QString trimmed = rawHeader.trimmed();
            const QChar last = trimmed.isEmpty() ? QChar() : trimmed.at(trimmed.size() - 1);
            if (identChar(last) || last == QLatin1Char('>')) {
                r.init = true;
                r.scope = ScopeKind::Init;
                return r;
            }
        }
        // a call statement at file scope ("foo(bar) {" in shell is a definition; elsewhere need a return type or a keyword)
        r.scope = ScopeKind::Function;
        r.name = bare;
        r.qualified = fm.name;
        if (!fm.receiver.isEmpty()) {
            static const QRegularExpression recvType(QStringLiteral("([A-Za-z_]\\w*)(?:\\[[^\\]]*\\])?\\s*$"));
            const QString recv = recvType.match(fm.receiver).captured(1);
            r.qualified = recv.isEmpty() ? bare : recv + QLatin1Char('.') + bare;
            r.kind = QStringLiteral("method");
        } else {
            r.kind = scope.kind == ScopeKind::Class || fm.name.contains(QLatin1String("::")) ? QStringLiteral("method") : QStringLiteral("function");
        }
        return r;
    }

    // ---- properties with accessor blocks (C#, Swift, Kotlin) -------------------------------------------
    if (scope.kind == ScopeKind::Class && (lang == QLatin1String("csharp") || lang == QLatin1String("swift") || lang == QLatin1String("kotlin"))) {
        static const QRegularExpression swiftVar(QStringLiteral("\\b(?:var|val|let)\\s+([A-Za-z_]\\w*)"));
        const QRegularExpressionMatch sv = swiftVar.match(simple);
        QString name = sv.hasMatch() ? sv.captured(1) : QString();
        if (name.isEmpty() && lang == QLatin1String("csharp")) {
            static const QRegularExpression lastIdent(QStringLiteral("([A-Za-z_]\\w*)\\s*$"));
            if (simple.count(QLatin1Char(' ')) >= 1)
                name = lastIdent.match(simple).captured(1);
        }
        if (!name.isEmpty() && !controlWords().contains(name)) {
            r.scope = ScopeKind::Function;
            r.kind = QStringLiteral("property");
            r.name = r.qualified = name;
        }
    }
    Q_UNUSED(headerFile);
    return r;
}

// A declaration ending in ';' at class / namespace scope: method prototypes, Qt signals, interface members.
bool classifyDecl(const QString &rawHeader, Scope &scope, const QString &lang, bool headerFile, Classified &out)
{
    const bool cls = scope.kind == ScopeKind::Class;
    const bool nsProto = (scope.kind == ScopeKind::File || scope.kind == ScopeKind::Namespace) && headerFile && isCFamily(lang);
    if (!cls && !nsProto)
        return false;
    if (!(isCFamily(lang) || lang == QLatin1String("java") || lang == QLatin1String("csharp") || lang == QLatin1String("ts")
          || lang == QLatin1String("kotlin") || lang == QLatin1String("swift") || lang == QLatin1String("dart")))
        return false;
    QString h = cleanHeader(rawHeader, lang, &scope);
    const QString simple = h.simplified();
    if (simple.isEmpty())
        return false;
    const QString fw = firstWord(simple);
    static const QSet<QString> skip = {QStringLiteral("using"), QStringLiteral("typedef"), QStringLiteral("friend"),
                                       QStringLiteral("return"), QStringLiteral("static_assert"), QStringLiteral("template")};
    if (skip.contains(fw) || controlWords().contains(fw))
        return false;
    const FnMatch fm = findFunction(simple, lang);
    if (fm.name.isEmpty())
        return false;
    const qsizetype assign = topLevelAssign(simple);
    if (assign >= 0 && assign < fm.parenOpen)
        return false; // int x = foo(1);
    const QString bare = bareName(fm.name);
    if (controlWords().contains(bare))
        return false;
    // Need a return type before the name, unless it's a constructor / destructor or a TS/Kotlin/Swift member.
    const QString before = simple.left(fm.nameStart).trimmed();
    const bool ctor = bare == scope.className || bare.startsWith(QLatin1Char('~'));
    const bool typeless = lang == QLatin1String("ts") || lang == QLatin1String("kotlin") || lang == QLatin1String("swift");
    if (before.isEmpty() && !ctor && !typeless)
        return false;
    out.scope = ScopeKind::Block;
    out.kind = scope.section == QLatin1String("signals") ? QStringLiteral("signal") : QStringLiteral("decl");
    out.name = bare;
    out.qualified = fm.name;
    return true;
}

int lineOfFirstNonSpace(const QString &s, qsizetype from, qsizetype to, const QVector<int> &lineAt)
{
    for (qsizetype k = from; k < to; ++k)
        if (!s.at(k).isSpace())
            return lineAt.at(k);
    return lineAt.at(std::min(to, s.size() - 1));
}

// Where a definition starts: the line naming it, plus the lines right above it that belong to the same
// declaration (a return type or template<> on its own line, an annotation) — not a macro call or label
// further up that only shares the statement because it has no ';'.
int definitionStartLine(const QString &s, qsizetype from, qsizetype to, const QString &name, const QVector<int> &lineAt,
                        const QStringList &lines)
{
    qsizetype at = -1;
    if (!name.isEmpty()) {
        for (qsizetype k = s.lastIndexOf(name, to - 1); k >= from; k = k > 0 ? s.lastIndexOf(name, k - 1) : -1) {
            const bool leftOk = k == 0 || !identChar(s.at(k - 1));
            const bool rightOk = k + name.size() >= s.size() || !identChar(s.at(k + name.size()));
            if (leftOk && rightOk) {
                at = k;
                break;
            }
        }
    }
    if (at < 0)
        return lineOfFirstNonSpace(s, from, to, lineAt);
    const int first = lineOfFirstNonSpace(s, from, to, lineAt);
    int line = lineAt.at(at);
    while (line > first) {
        const QString prev = lines.value(line - 2).trimmed();
        if (prev.isEmpty() || prev.endsWith(QLatin1Char(';')) || prev.endsWith(QLatin1Char('}')) || prev.endsWith(QLatin1Char('{'))
            || prev.endsWith(QLatin1Char(')')) || (prev.endsWith(QLatin1Char(':')) && !prev.endsWith(QLatin1String("::"))))
            break;
        static const QRegularExpression macroOnly(QStringLiteral("^[A-Z][A-Z0-9_]{2,}$"));
        if (macroOnly.match(prev).hasMatch())
            break;
        --line;
    }
    return line;
}

QString signatureOf(const QString &rawHeader, const QString &lang)
{
    static const QRegularExpression lineComment(QStringLiteral("(^|\\s)//[^\\n]*"));
    static const QRegularExpression blockComment(QStringLiteral("/\\*.*?\\*/"), QRegularExpression::DotMatchesEverythingOption);
    QString h = rawHeader;
    h.remove(blockComment);
    h.replace(lineComment, QStringLiteral("\\1"));
    h = cleanHeader(h, lang, nullptr).simplified();
    if (isCFamily(lang)) {
        // drop constructor initialisers
        static const QRegularExpression init(QStringLiteral("\\)\\s*(?:noexcept\\s*)?:(?!:).*$"));
        h.replace(init, QStringLiteral(")"));
    }
    if (h.size() > 200)
        h = h.left(199) + QChar(0x2026);
    return h;
}

void parseBrace(const QString &raw, const QString &s, const QString &lang, bool headerFile, const QString &fileBase, FileParse &fp)
{
    const qsizetype n = s.size();
    QVector<int> lineAt(n + 1);
    int line = 1;
    for (qsizetype i = 0; i < n; ++i) {
        lineAt[i] = line;
        if (s.at(i) == QLatin1Char('\n'))
            ++line;
    }
    lineAt[n] = line;
    const QStringList strippedLines = s.split(QLatin1Char('\n'));
    QVector<qsizetype> lineOffset(line + 2, n);
    lineOffset[1] = 0;
    for (qsizetype i = 0, l = 1; i < n; ++i)
        if (s.at(i) == QLatin1Char('\n'))
            lineOffset[++l] = i + 1;
    // A signature starts at the definition's own first line, not at whatever the statement swept up before it.
    auto sigFrom = [&lineOffset](qsizetype headerStart, int startLine) { return std::max(headerStart, lineOffset.value(startLine, headerStart)); };

    QList<Scope> stack;
    stack.append(Scope{});
    qsizetype headerStart = 0;
    int nest = 0;
    const bool qml = lang == QLatin1String("qml");
    // Languages without semicolons (or where they're optional): a line ends a statement unless it's inside ( … ).
    // Not C-family / Java / C# / Rust / PHP, whose signatures may span lines before the '{'.
    static const QSet<QString> lineLangs = {QStringLiteral("go"), QStringLiteral("js"), QStringLiteral("ts"), QStringLiteral("kotlin"),
                                            QStringLiteral("swift"), QStringLiteral("scala"), QStringLiteral("shell"), QStringLiteral("dart")};
    const bool lineStatements = lineLangs.contains(lang);
    auto enclosingSym = [&stack]() {
        for (qsizetype k = stack.size() - 1; k >= 0; --k)
            if (stack.at(k).sym >= 0)
                return stack.at(k).sym;
        return -1;
    };
    auto qualify = [&fp, &enclosingSym, &lang](const QString &q) {
        const int p = enclosingSym();
        if (p < 0 || q.contains(QLatin1String("::")))
            return q;
        const QString sep = isCFamily(lang) || lang == QLatin1String("rust") || lang == QLatin1String("php") ? QStringLiteral("::")
                                                                                                                 : QStringLiteral(".");
        return fp.symbols.at(p).qualified + sep + q;
    };
    auto addSymbol = [&](const Classified &c, int startLine, int endLine, const QString &sig) {
        Symbol sym;
        sym.name = c.name;
        sym.qualified = qualify(c.qualified);
        sym.kind = c.kind;
        sym.line = startLine;
        sym.endLine = endLine;
        sym.parent = enclosingSym();
        sym.signature = sig;
        fp.symbols.append(sym);
        return int(fp.symbols.size() - 1);
    };
    // QML line statements: property / signal / id
    auto qmlStatement = [&](qsizetype from, qsizetype to) {
        const QString st = s.mid(from, to - from).simplified();
        if (st.isEmpty())
            return;
        Scope &top = stack.last();
        if (top.kind != ScopeKind::Object)
            return;
        static const QRegularExpression idRe(QStringLiteral("^id\\s*:\\s*([A-Za-z_]\\w*)$"));
        const QRegularExpressionMatch im = idRe.match(st);
        if (im.hasMatch()) {
            if (top.sym < 0) {
                // the object this id names becomes a symbol (its scope has none yet, so it qualifies by its parent)
                Classified c;
                c.kind = QStringLiteral("object");
                c.name = c.qualified = im.captured(1);
                const int idx = addSymbol(c, top.startLine, top.startLine, top.className + QStringLiteral(" { id: ") + im.captured(1) + QLatin1Char('}'));
                stack.last().sym = idx;
            }
            return;
        }
        static const QRegularExpression propRe(QStringLiteral(
            "^(?:(?:default|required|readonly|final|virtual|override)\\s+)*property\\s+[\\w.<>]+\\s+([A-Za-z_]\\w*)"));
        const QRegularExpressionMatch pm = propRe.match(st);
        if (pm.hasMatch()) {
            Classified c;
            c.kind = QStringLiteral("property");
            c.name = c.qualified = pm.captured(1);
            const int l = lineOfFirstNonSpace(s, from, to, lineAt);
            addSymbol(c, l, lineAt.at(std::max(from, to - 1)), signatureOf(raw.mid(from, to - from), lang));
            return;
        }
        static const QRegularExpression sigRe(QStringLiteral("^signal\\s+([A-Za-z_]\\w*)"));
        const QRegularExpressionMatch sm = sigRe.match(st);
        if (sm.hasMatch()) {
            Classified c;
            c.kind = QStringLiteral("signal");
            c.name = c.qualified = sm.captured(1);
            const int l = lineOfFirstNonSpace(s, from, to, lineAt);
            addSymbol(c, l, l, signatureOf(raw.mid(from, to - from), lang));
        }
    };

    for (qsizetype i = 0; i < n; ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('(') || (c == QLatin1Char('[') && !qml)) {
            ++nest;
        } else if ((c == QLatin1Char(')') || (c == QLatin1Char(']') && !qml)) && nest > 0) {
            --nest;
        } else if (c == QLatin1Char('\n') && qml && nest == 0) {
            qmlStatement(headerStart, i);
            headerStart = i + 1;
        } else if (c == QLatin1Char('\n') && lineStatements && nest == 0) {
            // keep a statement whose line ends in an operator or a comma going ("a =\n  b", "extends A,\n B")
            qsizetype k = i - 1;
            while (k >= headerStart && (s.at(k) == QLatin1Char(' ') || s.at(k) == QLatin1Char('\t')))
                --k;
            if (k < headerStart || !QStringLiteral("=,+-*/&|.?:<>").contains(s.at(k)) || (s.at(k) == QLatin1Char('>') && k > 0 && s.at(k - 1) == QLatin1Char('=')))
                headerStart = i + 1;
        } else if (c == QLatin1Char(';') && nest == 0) {
            if (qml) {
                qmlStatement(headerStart, i);
            } else {
                Classified d;
                const QString header = s.mid(headerStart, i - headerStart);
                if (classifyDecl(header, stack.last(), lang, headerFile, d)) {
                    const int startLine = definitionStartLine(s, headerStart, i, d.name, lineAt, strippedLines);
                    addSymbol(d, startLine, lineAt.at(i), signatureOf(raw.mid(sigFrom(headerStart, startLine), i - sigFrom(headerStart, startLine)), lang));
                }
            }
            headerStart = i + 1;
        } else if (c == QLatin1Char('{')) {
            Scope sc;
            sc.outerNest = nest;
            if (nest > 0 || stack.last().kind == ScopeKind::Init) {
                sc.kind = ScopeKind::Block;
                sc.resumeHeader = headerStart; // a lambda / initialiser list inside a statement
                stack.append(sc);
                nest = 0;
                headerStart = i + 1;
                continue;
            } else {
                const QString header = s.mid(headerStart, i - headerStart);
                const Classified cl = classify(header, stack.last(), lang, headerFile, fileBase);
                sc.kind = cl.scope;
                if (cl.init) {
                    sc.resumeHeader = headerStart;
                    stack.append(sc);
                    nest = 0;
                    headerStart = i + 1;
                    continue; // the header goes on after the initialiser
                }
                if (sc.kind == ScopeKind::Object) {
                    sc.startLine = lineOfFirstNonSpace(s, headerStart, i + 1, lineAt);
                    sc.className = s.mid(headerStart, i - headerStart).simplified().section(QLatin1Char(':'), -1).trimmed();
                }
                if (!cl.name.isEmpty()) {
                    const int startLine = definitionStartLine(s, headerStart, i, cl.name, lineAt, strippedLines);
                    sc.sym = addSymbol(cl, startLine, lineAt.at(i), signatureOf(raw.mid(sigFrom(headerStart, startLine), i - sigFrom(headerStart, startLine)), lang));
                    if (sc.kind == ScopeKind::Class)
                        sc.className = cl.name;
                }
            }
            stack.append(sc);
            nest = 0;
            headerStart = i + 1;
        } else if (c == QLatin1Char('}')) {
            if (stack.size() > 1) {
                const Scope sc = stack.takeLast();
                if (sc.sym >= 0)
                    fp.symbols[sc.sym].endLine = lineAt.at(i);
                nest = sc.outerNest;
                if (sc.resumeHeader >= 0) {
                    headerStart = sc.resumeHeader; // still in the statement that holds this block
                    continue;
                }
            }
            headerStart = i + 1;
        }
    }
    // Unclosed scopes (a truncated or mis-scanned file): end at the last line.
    for (const Scope &sc : stack)
        if (sc.sym >= 0 && fp.symbols.at(sc.sym).endLine < fp.symbols.at(sc.sym).line)
            fp.symbols[sc.sym].endLine = line;
}

// ---------------------------------------------------------------------------
// Indentation / keyword-end languages, markdown, cmake
// ---------------------------------------------------------------------------

int indentOf(QStringView l)
{
    int k = 0;
    for (const QChar c : l) {
        if (c == QLatin1Char(' '))
            ++k;
        else if (c == QLatin1Char('\t'))
            k += 4;
        else
            break;
    }
    return k;
}

void parsePython(const QStringList &rawLines, const QStringList &lines, FileParse &fp)
{
    static const QRegularExpression defRe(QStringLiteral("^(\\s*)(?:async\\s+)?(def|class)\\s+([A-Za-z_]\\w*)"));
    struct Open { int sym; int indent; };
    QList<Open> open;
    int paren = 0;
    int lastCode = 0;
    auto closeTo = [&](int indent, int endLine) {
        while (!open.isEmpty() && open.last().indent >= indent) {
            fp.symbols[open.last().sym].endLine = std::max(fp.symbols.at(open.last().sym).line, endLine);
            open.removeLast();
        }
    };
    for (int i = 0; i < lines.size(); ++i) {
        const QString &l = lines.at(i);
        const bool blankLine = l.trimmed().isEmpty();
        if (!blankLine && paren == 0) {
            const int ind = indentOf(l);
            closeTo(ind, lastCode);
            const QRegularExpressionMatch m = defRe.match(l);
            if (m.hasMatch()) {
                Symbol s;
                s.name = m.captured(3);
                const bool isClass = m.captured(2) == QLatin1String("class");
                s.parent = open.isEmpty() ? -1 : open.last().sym;
                const bool inClass = s.parent >= 0 && fp.symbols.at(s.parent).kind == QLatin1String("class");
                s.kind = isClass ? QStringLiteral("class") : inClass ? QStringLiteral("method") : QStringLiteral("function");
                s.qualified = s.parent >= 0 ? fp.symbols.at(s.parent).qualified + QLatin1Char('.') + s.name : s.name;
                s.line = s.endLine = i + 1;
                // signature: up to the ':' that ends the header (may span lines)
                QString sig;
                int p = 0;
                for (int k = i; k < lines.size() && k < i + 12; ++k) {
                    const QString &ll = lines.at(k);
                    bool done = false;
                    for (qsizetype c = 0; c < ll.size(); ++c) {
                        const QChar ch = ll.at(c);
                        if (ch == QLatin1Char('(') || ch == QLatin1Char('['))
                            ++p;
                        else if ((ch == QLatin1Char(')') || ch == QLatin1Char(']')) && p > 0)
                            --p;
                        else if (ch == QLatin1Char(':') && p == 0) {
                            sig += rawLines.at(k).left(c);
                            done = true;
                            break;
                        }
                    }
                    if (done)
                        break;
                    sig += rawLines.at(k) + QLatin1Char(' ');
                }
                s.signature = sig.simplified().left(200);
                fp.symbols.append(s);
                open.append({int(fp.symbols.size() - 1), ind});
            }
        }
        for (const QChar ch : l) {
            if (ch == QLatin1Char('(') || ch == QLatin1Char('[') || ch == QLatin1Char('{'))
                ++paren;
            else if ((ch == QLatin1Char(')') || ch == QLatin1Char(']') || ch == QLatin1Char('}')) && paren > 0)
                --paren;
        }
        if (!blankLine)
            lastCode = i + 1;
    }
    closeTo(0, lastCode);
}

// Ruby / Lua / Elixir / Julia: definitions closed by "end" at the same indentation.
void parseEndLang(const QStringList &lines, const QString &lang, FileParse &fp)
{
    static const QRegularExpression ruby(QStringLiteral("^(\\s*)(def|class|module)\\s+(self\\.)?([A-Za-z_][\\w.:?!=]*)"));
    static const QRegularExpression lua(QStringLiteral("^(\\s*)(?:local\\s+)?function\\s+([A-Za-z_][\\w.:]*)|^(\\s*)(?:local\\s+)?([A-Za-z_][\\w.]*)\\s*=\\s*function\\b"));
    struct Open { int sym; int indent; };
    QList<Open> open;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &l = lines.at(i);
        if (l.trimmed().isEmpty())
            continue;
        const int ind = indentOf(l);
        const QString t = l.trimmed();
        if ((t == QLatin1String("end") || t.startsWith(QLatin1String("end ")) || t.startsWith(QLatin1String("end)"))
             || t.startsWith(QLatin1String("end,")))
            && !open.isEmpty()) {
            // close the innermost open definition at this indentation or deeper
            for (qsizetype k = open.size() - 1; k >= 0; --k)
                if (open.at(k).indent >= ind) {
                    for (qsizetype j = open.size() - 1; j >= k; --j)
                        fp.symbols[open.at(j).sym].endLine = i + 1;
                    open.resize(k);
                    break;
                }
            continue;
        }
        Symbol s;
        if (lang == QLatin1String("lua")) {
            const QRegularExpressionMatch m = lua.match(l);
            if (!m.hasMatch())
                continue;
            const QString name = m.captured(2).isEmpty() ? m.captured(4) : m.captured(2);
            s.qualified = name;
            s.name = name.section(QRegularExpression(QStringLiteral("[.:]")), -1);
            s.kind = name.contains(QLatin1Char(':')) || name.contains(QLatin1Char('.')) ? QStringLiteral("method") : QStringLiteral("function");
        } else {
            const QRegularExpressionMatch m = ruby.match(l);
            if (!m.hasMatch())
                continue;
            const QString kw = m.captured(2);
            s.name = m.captured(4).section(QLatin1Char('.'), -1);
            s.kind = kw == QLatin1String("def") ? QStringLiteral("method") : kw == QLatin1String("module") ? QStringLiteral("namespace") : QStringLiteral("class");
            if (t.contains(QRegularExpression(QStringLiteral("^def\\s.*=\\s*\\S"))) || t.endsWith(QLatin1String("; end"))) {
                s.parent = open.isEmpty() ? -1 : open.last().sym;
                s.qualified = s.parent >= 0 ? fp.symbols.at(s.parent).qualified + QLatin1Char('.') + s.name : s.name;
                s.line = s.endLine = i + 1;
                s.signature = t.left(200);
                fp.symbols.append(s);
                continue; // one-line def
            }
        }
        s.parent = open.isEmpty() ? -1 : open.last().sym;
        if (s.qualified.isEmpty())
            s.qualified = s.parent >= 0 ? fp.symbols.at(s.parent).qualified + QLatin1Char('.') + s.name : s.name;
        s.line = s.endLine = i + 1;
        s.signature = t.left(200);
        fp.symbols.append(s);
        open.append({int(fp.symbols.size() - 1), ind});
    }
    for (const Open &o : open)
        fp.symbols[o.sym].endLine = int(lines.size());
}

void parseMarkdown(const QStringList &lines, FileParse &fp)
{
    static const QRegularExpression h(QStringLiteral("^(#{1,6})\\s+(.+?)\\s*#*\\s*$"));
    struct Open { int sym; int level; };
    QList<Open> open;
    bool fence = false;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &l = lines.at(i);
        if (l.trimmed().startsWith(QLatin1String("```")) || l.trimmed().startsWith(QLatin1String("~~~"))) {
            fence = !fence;
            continue;
        }
        if (fence)
            continue;
        const QRegularExpressionMatch m = h.match(l);
        if (!m.hasMatch())
            continue;
        const int level = int(m.captured(1).size());
        while (!open.isEmpty() && open.last().level >= level) {
            fp.symbols[open.last().sym].endLine = i;
            open.removeLast();
        }
        Symbol s;
        s.name = m.captured(2).left(120);
        s.qualified = s.name;
        s.kind = QStringLiteral("heading");
        s.line = s.endLine = i + 1;
        s.parent = open.isEmpty() ? -1 : open.last().sym;
        s.signature = l.trimmed().left(200);
        fp.symbols.append(s);
        open.append({int(fp.symbols.size() - 1), level});
    }
    for (const Open &o : open)
        fp.symbols[o.sym].endLine = int(lines.size());
}

void parseCMake(const QStringList &lines, FileParse &fp)
{
    static const QRegularExpression start(QStringLiteral("^\\s*(function|macro)\\s*\\(\\s*([A-Za-z_][\\w-]*)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression end(QStringLiteral("^\\s*end(function|macro)\\s*\\("), QRegularExpression::CaseInsensitiveOption);
    int open = -1;
    for (int i = 0; i < lines.size(); ++i) {
        const QRegularExpressionMatch m = start.match(lines.at(i));
        if (m.hasMatch()) {
            Symbol s;
            s.name = s.qualified = m.captured(2);
            s.kind = m.captured(1).toLower() == QLatin1String("macro") ? QStringLiteral("macro") : QStringLiteral("function");
            s.line = s.endLine = i + 1;
            s.signature = lines.at(i).trimmed().left(200);
            fp.symbols.append(s);
            open = int(fp.symbols.size() - 1);
        } else if (open >= 0 && end.match(lines.at(i)).hasMatch()) {
            fp.symbols[open].endLine = i + 1;
            open = -1;
        }
    }
}

// #define NAME and Q_PROPERTY(type name READ …) in C / C++.
void parseCExtras(const QStringList &rawLines, const QStringList &lines, FileParse &fp)
{
    static const QRegularExpression def(QStringLiteral("^\\s*#\\s*define\\s+([A-Za-z_]\\w*)"));
    static const QRegularExpression prop(QStringLiteral("\\bQ_PROPERTY\\s*\\(\\s*([^()]*?)\\s+\\*?\\s*([A-Za-z_]\\w*)\\s+(?:READ|MEMBER|BINDABLE)\\b"));
    for (int i = 0; i < rawLines.size(); ++i) {
        const QString &l = rawLines.at(i);
        const QRegularExpressionMatch dm = def.match(l);
        if (dm.hasMatch()) {
            Symbol s;
            s.name = s.qualified = dm.captured(1);
            s.kind = QStringLiteral("macro");
            s.line = s.endLine = i + 1;
            int k = i;
            while (k + 1 < rawLines.size() && rawLines.at(k).trimmed().endsWith(QLatin1Char('\\')))
                ++k;
            s.endLine = k + 1;
            s.signature = l.trimmed().left(200);
            fp.symbols.append(s);
            continue;
        }
        if (!lines.at(i).contains(QLatin1String("Q_PROPERTY")))
            continue;
        const QRegularExpressionMatch pm = prop.match(l);
        if (pm.hasMatch()) {
            Symbol s;
            s.name = pm.captured(2);
            s.kind = QStringLiteral("property");
            s.line = s.endLine = i + 1;
            s.signature = l.trimmed().left(200);
            s.parent = -1;
            // parent: the innermost class containing this line (fixed up by the caller's sort)
            for (qsizetype k = fp.symbols.size() - 1; k >= 0; --k) {
                const Symbol &c = fp.symbols.at(k);
                if ((c.kind == QLatin1String("class") || c.kind == QLatin1String("struct")) && c.line <= i + 1 && c.endLine >= i + 1) {
                    s.parent = int(k);
                    break;
                }
            }
            s.qualified = s.parent >= 0 ? fp.symbols.at(s.parent).qualified + QStringLiteral("::") + s.name : s.name;
            fp.symbols.append(s);
        }
    }
}

void collectImports(const QStringList &rawLines, const QString &lang, FileParse &fp)
{
    static const QRegularExpression inc(QStringLiteral("^\\s*#\\s*(?:include|import)\\s*[\"<]([^\">]+)[\">]"));
    static const QRegularExpression jsFrom(QStringLiteral("(?:\\bfrom\\s*|\\bimport\\s*\\(?\\s*|\\brequire\\s*\\(\\s*)['\"](\\.{1,2}/[^'\"]+)['\"]"));
    static const QRegularExpression pyFrom(QStringLiteral("^\\s*from\\s+(\\.*[\\w.]*)\\s+import\\b|^\\s*import\\s+([\\w.]+)"));
    static const QRegularExpression javaImp(QStringLiteral("^\\s*import\\s+(?:static\\s+)?([\\w.]+)\\s*;?"));
    static const QRegularExpression qmlImp(QStringLiteral("^\\s*import\\s+\"([^\"]+)\""));
    static const QRegularExpression rustMod(QStringLiteral("^\\s*(?:pub\\s+)?mod\\s+([A-Za-z_]\\w*)\\s*;"));
    QSet<QString> seen;
    auto add = [&](const QString &s) {
        if (!s.isEmpty() && !seen.contains(s)) {
            seen.insert(s);
            fp.imports << s;
        }
    };
    for (const QString &l : rawLines) {
        if (isCFamily(lang)) {
            const QRegularExpressionMatch m = inc.match(l);
            if (m.hasMatch() && l.contains(QLatin1Char('"')))
                add(m.captured(1));
        } else if (lang == QLatin1String("js") || lang == QLatin1String("ts")) {
            QRegularExpressionMatchIterator it = jsFrom.globalMatch(l);
            while (it.hasNext())
                add(it.next().captured(1));
        } else if (lang == QLatin1String("python")) {
            const QRegularExpressionMatch m = pyFrom.match(l);
            if (m.hasMatch())
                add(m.captured(1).isEmpty() ? m.captured(2) : m.captured(1));
        } else if (lang == QLatin1String("java") || lang == QLatin1String("kotlin") || lang == QLatin1String("scala")) {
            const QRegularExpressionMatch m = javaImp.match(l);
            if (m.hasMatch())
                add(m.captured(1));
        } else if (lang == QLatin1String("qml")) {
            const QRegularExpressionMatch m = qmlImp.match(l);
            if (m.hasMatch())
                add(m.captured(1));
        } else if (lang == QLatin1String("rust")) {
            const QRegularExpressionMatch m = rustMod.match(l);
            if (m.hasMatch())
                add(QStringLiteral("mod:") + m.captured(1));
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// parse()
// ---------------------------------------------------------------------------

FileParse parse(const QString &path, const QString &textIn)
{
    FileParse fp;
    QString text = textIn;
    text.remove(QLatin1Char('\r'));
    fp.lang = languageFor(path);
    fp.lineHashes = lineHashes(text);
    const QStringList rawLines = text.split(QLatin1Char('\n'));
    fp.lines = int(rawLines.size()) - (text.endsWith(QLatin1Char('\n')) ? 1 : 0);
    const QString lower = path.toLower();
    const bool headerFile = lower.endsWith(QLatin1String(".h")) || lower.endsWith(QLatin1String(".hpp"))
                            || lower.endsWith(QLatin1String(".hh")) || lower.endsWith(QLatin1String(".hxx"));
    const QString fileBase = QFileInfo(path).completeBaseName();

    QString stripped;
    if (!fp.lang.isEmpty() && fp.lang != QLatin1String("markdown")) {
        stripped = strip(text, fp.lang);
        const QStringList lines = stripped.split(QLatin1Char('\n'));
        if (fp.lang == QLatin1String("python"))
            parsePython(rawLines, lines, fp);
        else if (fp.lang == QLatin1String("ruby") || fp.lang == QLatin1String("lua"))
            parseEndLang(lines, fp.lang, fp);
        else if (fp.lang == QLatin1String("cmake"))
            parseCMake(lines, fp);
        else if (isBraceLang(fp.lang) && fp.lang != QLatin1String("css"))
            parseBrace(text, stripped, fp.lang, headerFile, fileBase, fp);
        if (isCFamily(fp.lang))
            parseCExtras(rawLines, lines, fp);
        collectImports(rawLines, fp.lang, fp);
    } else if (fp.lang == QLatin1String("markdown")) {
        parseMarkdown(rawLines, fp);
        stripped = text;
    } else {
        stripped = text;
    }

    // Source order, parents re-pointed.
    QVector<int> order(fp.symbols.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&fp](int a, int b) {
        const Symbol &x = fp.symbols.at(a), &y = fp.symbols.at(b);
        return x.line != y.line ? x.line < y.line : x.endLine > y.endLine;
    });
    QVector<int> newIndex(fp.symbols.size());
    QList<Symbol> sorted;
    sorted.reserve(fp.symbols.size());
    for (int i = 0; i < order.size(); ++i) {
        newIndex[order.at(i)] = i;
        sorted.append(fp.symbols.at(order.at(i)));
    }
    for (Symbol &s : sorted) {
        if (s.parent >= 0)
            s.parent = newIndex.at(s.parent);
        if (s.endLine < s.line)
            s.endLine = s.line;
    }
    fp.symbols = sorted;

    // Each line belongs to its innermost symbol: that symbol's references and search terms.
    const QStringList codeLines = stripped.split(QLatin1Char('\n'));
    const int nLines = int(rawLines.size());
    QVector<int> owner(nLines + 2, -1);
    for (int si = 0; si < fp.symbols.size(); ++si) {
        const Symbol &s = fp.symbols.at(si);
        for (int l = std::max(1, s.line); l <= std::min(nLines, s.endLine); ++l)
            owner[l] = si;
    }
    const QSet<QString> &kw = keywords();
    QVector<QSet<QString>> refSets(fp.symbols.size()), callSets(fp.symbols.size());
    QSet<QString> fileRefSet, fileCallSet;
    QVector<QString> ownText(fp.symbols.size());
    QString fileText;
    const bool code = !fp.lang.isEmpty() && fp.lang != QLatin1String("markdown");
    for (int l = 1; l <= nLines; ++l) {
        const int o = owner.at(l);
        const QString &rl = rawLines.at(l - 1);
        if (o >= 0) {
            if (ownText[o].size() < 6000)
                ownText[o] += rl + QLatin1Char('\n');
        } else if (fileText.size() < 6000) {
            fileText += rl + QLatin1Char('\n');
        }
        if (!code || l - 1 >= codeLines.size())
            continue;
        const QString &cl = codeLines.at(l - 1);
        QSet<QString> &into = o >= 0 ? refSets[o] : fileRefSet;
        QSet<QString> &called = o >= 0 ? callSets[o] : fileCallSet;
        if (into.size() >= 400)
            continue;
        const QChar *d = cl.constData();
        const qsizetype n = cl.size();
        for (qsizetype i = 0; i < n;) {
            if (!identStart(d[i]) || (i > 0 && identChar(d[i - 1]))) {
                ++i;
                continue;
            }
            qsizetype j = i;
            while (j < n && identChar(d[j]))
                ++j;
            if (j - i >= 3) {
                const QString id(d + i, j - i);
                if (!kw.contains(id)) {
                    into.insert(id);
                    // a call (or a qualified / decorator use): what a function's reference has to look like, so a
                    // variable that shares a function's name isn't a use of it
                    qsizetype k = j;
                    while (k < n && d[k].isSpace())
                        ++k;
                    if ((k < n && d[k] == QLatin1Char('(')) || (i >= 2 && d[i - 1] == QLatin1Char(':') && d[i - 2] == QLatin1Char(':'))
                        || (i >= 1 && d[i - 1] == QLatin1Char('@')))
                        called.insert(id);
                }
            }
            i = j;
        }
    }
    for (int si = 0; si < fp.symbols.size(); ++si) {
        Symbol &s = fp.symbols[si];
        refSets[si].remove(s.name);
        callSets[si].remove(s.name);
        s.refs = QStringList(refSets.at(si).cbegin(), refSets.at(si).cend());
        std::sort(s.refs.begin(), s.refs.end());
        s.calls = QStringList(callSets.at(si).cbegin(), callSets.at(si).cend());
        std::sort(s.calls.begin(), s.calls.end());
        s.terms = termCounts(ownText.at(si));
    }
    fp.fileRefs = QStringList(fileRefSet.cbegin(), fileRefSet.cend());
    std::sort(fp.fileRefs.begin(), fp.fileRefs.end());
    fp.fileCalls = QStringList(fileCallSet.cbegin(), fileCallSet.cend());
    std::sort(fp.fileCalls.begin(), fp.fileCalls.end());
    fp.fileTerms = termCounts(fileText.isEmpty() ? QStringView(text) : QStringView(fileText));
    return fp;
}

// ---------------------------------------------------------------------------
// Serialisation
// ---------------------------------------------------------------------------

void write(QDataStream &out, const FileParse &f)
{
    out << f.lang << qint32(f.lines) << f.imports << f.fileRefs << f.fileCalls << f.fileTerms << f.lineHashes << qint32(f.symbols.size());
    for (const Symbol &s : f.symbols)
        out << s.name << s.qualified << s.kind << qint32(s.line) << qint32(s.endLine) << qint32(s.parent) << s.signature << s.refs << s.calls
            << s.terms;
}

void read(QDataStream &in, FileParse &f)
{
    qint32 lines = 0, count = 0;
    in >> f.lang >> lines >> f.imports >> f.fileRefs >> f.fileCalls >> f.fileTerms >> f.lineHashes >> count;
    f.lines = lines;
    f.symbols.clear();
    for (qint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        Symbol s;
        qint32 a = 0, b = 0, p = -1;
        in >> s.name >> s.qualified >> s.kind >> a >> b >> p >> s.signature >> s.refs >> s.calls >> s.terms;
        s.line = a;
        s.endLine = b;
        s.parent = p;
        f.symbols.append(s);
    }
}

} // namespace CodeParse

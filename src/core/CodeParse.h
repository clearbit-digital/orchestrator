#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

class QDataStream;

// Structural code extraction for the code index (see CodeIndex): definitions with their line spans,
// signatures, the identifiers each body mentions (bare-name reference edges) and imports.
//
// No grammars or external tools: comments and strings are blanked out, then brace languages
// (C/C++, Java, Kotlin, C#, JS/TS, Go, Rust, Swift, PHP, Dart, Scala, QML, shell …) are scanned as
// statements and blocks, and indentation languages (Python, Ruby, Lua) line by line. Markdown
// headings become symbols too. It is a heuristic, like a tags file: good enough to rank, navigate
// and outline, not a compiler.
namespace CodeParse {

struct Symbol {
    QString name;       // bare name: "requestTitle"
    QString qualified;  // with its containers: "AppController::requestTitle"
    QString kind;       // function | method | class | struct | enum | interface | namespace | trait | impl | type
                        // | component | object | property | signal | macro | decl | heading
    int line = 0;       // first line, 1-based
    int endLine = 0;    // last line (inclusive)
    int parent = -1;    // index of the enclosing symbol in FileParse::symbols, -1 = top level
    QString signature;  // the definition's header, whitespace-normalised, ≤ 200 chars
    QStringList refs;   // identifiers its own code uses (not its children's), unique, for reference edges
    QStringList calls;  // the refs it calls: followed by "(", or after "::" or "@" (sorted)
    QHash<QString, int> terms; // search terms of its text (comments included), for ranking
};

struct FileParse {
    QString lang;                 // "" = plain text / data (file node only)
    int lines = 0;
    QList<Symbol> symbols;        // in source order
    QStringList imports;          // raw import targets: "core/Agent.h", "./util", "a.b.c"
    QStringList fileRefs;         // identifiers used outside any symbol
    QStringList fileCalls;        // those of them called
    QHash<QString, int> fileTerms; // search terms of the file head (path words are added by the index)
    QVector<quint32> lineHashes;  // one per non-blank line (whitespace-insensitive), for change ratios
};

// Language id for a path ("cpp", "python", "qml", "markdown", …); "" when the file is indexed as text only.
QString languageFor(const QString &path);
// Whether a path is worth indexing at all (source, docs, config — not binaries, lock files, minified bundles).
bool indexable(const QString &path);
// Human name of a language id ("C++", "Python", …).
QString languageName(const QString &lang);

FileParse parse(const QString &path, const QString &text);

// Lower-case search words of an identifier or phrase: "requestTitle" → request, title, requesttitle.
QStringList words(const QString &text);
// words() of a whole text, counted, stopwords dropped.
QHash<QString, int> termCounts(QStringView text, int maxChars = 6000);
// Query words: like words(), with stopwords dropped and duplicates removed.
QStringList queryTerms(const QString &query);

// Per-line hashes of a text (non-blank lines, whitespace-insensitive).
QVector<quint32> lineHashes(QStringView text);
// Share of lines that differ between two versions (0 = same, 1 = nothing in common), as a multiset diff.
double changeRatio(const QVector<quint32> &before, const QVector<quint32> &after);
// Number of lines that differ (added + removed) between two versions.
int changedLines(const QVector<quint32> &before, const QVector<quint32> &after);

// Serialisation for the parse cache.
void write(QDataStream &out, const FileParse &f);
void read(QDataStream &in, FileParse &f);

} // namespace CodeParse

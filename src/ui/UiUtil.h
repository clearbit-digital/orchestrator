#pragma once

#include <QHash>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>

// QML singleton `Ui` — text helpers for the front end:
//   markdown → styled rich-text segments (prose + fenced code blocks),
//   lightweight syntax highlighting, line diffs and fuzzy matching.
class UiUtil : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Ui)
    QML_SINGLETON

    // Colors / fonts used when generating HTML (set from Theme.qml).
    // keys: text, muted, faint, link, codeFg, codeBg, border, mono, sans, basePx,
    //       kw, str, num, com, fn, type, prop, var, punct
    Q_PROPERTY(QVariantMap colors READ colors WRITE setColors NOTIFY colorsChanged)

public:
    explicit UiUtil(QObject *parent = nullptr);

    QVariantMap colors() const { return m_colors; }
    void setColors(const QVariantMap &c);

    // Splits markdown into segments:
    //   {type: "md",   html}                 — prose rendered to rich text
    //   {type: "code", code, lang, html}     — fenced code block (html = highlighted)
    // Sets the application's default font family (first choice, then the usual fallbacks) at runtime.
    Q_INVOKABLE void setAppFont(const QString &family);

    Q_INVOKABLE QVariantList markdown(const QString &md) const;
    // Prose-only markdown → rich text (no code-fence splitting).
    Q_INVOKABLE QString markdownToHtml(const QString &md) const;
    // Plain text with `inline code` → rich text (for side-channel bubbles).
    Q_INVOKABLE QString inlineHtml(const QString &text) const;
    // Markdown → plain text for copying: no code fences, backticks, emphasis, heading / quote markers or link syntax.
    // List bullets and link URLs are kept.
    Q_INVOKABLE QString plainText(const QString &md) const;
    // Code → highlighted rich text (<pre> block).
    Q_INVOKABLE QString highlight(const QString &code, const QString &lang) const;
    // Line diff. Entries: {t: "ctx"|"del"|"add", text}
    Q_INVOKABLE QVariantList diff(const QString &before, const QString &after) const;
    // Fuzzy subsequence score; -1 = no match, higher = better.
    Q_INVOKABLE int fuzzyScore(const QString &needle, const QString &haystack) const;

    Q_INVOKABLE QString langForPath(const QString &path) const;
    Q_INVOKABLE QString fileName(const QString &path) const;
    Q_INVOKABLE QString dirName(const QString &path) const;
    Q_INVOKABLE int lineCount(const QString &text) const;
    Q_INVOKABLE QString firstLines(const QString &text, int n) const;
    Q_INVOKABLE QString escapeHtml(const QString &text) const;
    // file:// URL for a local path (spaces, '#', '%' … encoded). Use instead of "file://" + path.
    Q_INVOKABLE QUrl fileUrl(const QString &path) const;
    // Links that are safe to open without asking: http(s) and mailto. Anything else in agent output
    // (file://, custom schemes, relative paths) could launch local handlers.
    Q_INVOKABLE bool isWebLink(const QString &url) const;

signals:
    void colorsChanged();

private:
    QString c(const char *key, const char *fallback) const;
    QString proseToHtml(const QString &md) const;
    // HTML of a rendered markdown block, from m_htmlCache when the same block was rendered before.
    QString cachedHtml(const QString &key, const std::function<QString()> &render) const;

    QVariantMap m_colors;
    mutable QHash<QString, QString> m_htmlCache; // block key -> HTML (cleared when colors change)
};

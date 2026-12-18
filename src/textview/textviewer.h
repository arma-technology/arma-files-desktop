/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TEXT_VIEWER_H
#define TEXT_VIEWER_H

#include "../contentviewer.h"
#include "textprofile.h"

#include <QFutureWatcher>
#include <QPlainTextEdit>
#include <QPointer>

class QLabel;
class QLineEdit;
class QListWidget;
class QStackedWidget;
class QTextBrowser;
class QToolButton;

/** Plain text view with line numbers in a margin. */
class CodeView : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit CodeView(QWidget *parent = nullptr);

    int lineNumberAreaWidth() const;
    void paintLineNumbers(QPaintEvent *event);

    /** Shows @p line (from zero) at the top third of the view. */
    void goToLine(int line);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateMargin();
    QWidget *m_lineNumbers;
};

/**
 * Search field under a view: the next match with Enter or F3, the previous
 * one with Shift, Escape hides it. The view does the searching.
 */
class FindBar : public QWidget
{
    Q_OBJECT

public:
    explicit FindBar(QWidget *parent = nullptr);

    QString text() const;
    void open();
    /** "3 of 12", "Not found" or nothing. */
    void setResult(const QString &result, bool found);

Q_SIGNALS:
    void searchChanged(const QString &text);
    void next();
    void previous();
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QLineEdit *m_field;
    QLabel *m_result;
};

/**
 * Viewer of text and technical files ported from ARMA Files: the encoding is
 * recognised, lines are numbered, code and data are coloured, Markdown is
 * shown formatted, and Markdown headings or declarations in code make an
 * outline in the side panel. A reader on purpose, not an editor — editing
 * stays in Kate ("Open in…").
 */
class TextViewer : public ContentViewer
{
    Q_OBJECT

public:
    explicit TextViewer(QWidget *parent = nullptr);
    ~TextViewer() override;

    static bool supports(const QString &fileName, const QString &mimeType);

    void openFile(const QUrl &url, const QString &mimeType) override;
    QWidget *sidePanel() const override;
    QWidget *toolBar() const override;

private:
    struct Loaded {
        TextDocument document;
        QList<OutlineEntry> outline;
        QString error;
    };

    void setUp(const Loaded &result);
    void showError(const QString &error);
    QWidget *createToolBar();
    QWidget *createOutline();
    void setFormatted(bool formatted);
    void goToEntry(int index);
    void search(const QString &text, bool backward = false, bool fromStart = false);
    void highlightMatches(const QString &text);
    void openSearch();
    void closeSearch();

    QUrl m_url;
    TextProfile m_profile;
    TextDocument m_document;
    QList<OutlineEntry> m_outline;
    QFutureWatcher<Loaded> m_loading;
    QStackedWidget *m_stack;
    QLabel *m_status;
    CodeView *m_code;
    QTextBrowser *m_markdown = nullptr;
    FindBar *m_findBar;
    QPointer<QWidget> m_toolBar;
    QPointer<QWidget> m_sidePanel;
    QPointer<QToolButton> m_formattedButton;
    QPointer<QToolButton> m_wrapButton;
    QObject *m_highlighter = nullptr;
};

#endif

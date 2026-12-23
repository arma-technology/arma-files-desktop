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
#include <QPointer>

class QAction;
class QLabel;
class QLineEdit;
class QListWidget;
class QStackedWidget;
class QTextBrowser;
class QTimer;
class QToolButton;

namespace KTextEditor
{
class Document;
class View;
}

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
 * Text and technical files ported from ARMA Files, edited in the editor of
 * Kate (KTextEditor): the encoding is recognised (CP1250 files from Polish
 * Windows too), lines are numbered and coloured, Markdown is shown formatted
 * with the source one click away, and Markdown headings or declarations in
 * code make an outline in the side panel. Changes are saved with Ctrl+S or
 * the Save button; files inside archives open read-only.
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
    bool hasUnsavedChanges() const override;
    bool save() override;
    QString unsavedChangesText() const override;
    QList<QAction *> shortcutActions() const override;

private:
    struct Detected {
        QString encoding;
        QString error;
    };

    void setUp(const QString &encoding);
    void documentLoaded();
    void showError(const QString &error);
    QWidget *createToolBar();
    void updateInfo();
    void updateOutline();
    void showOutline(const QList<OutlineEntry> &outline);
    void setFormatted(bool formatted);
    void goToEntry(int index);
    void openSearch();
    void search(const QString &text, bool backward = false, bool fromStart = false);
    void highlightMatches(const QString &text);

    QUrl m_url;
    TextProfile m_profile;
    QString m_encoding;
    QList<OutlineEntry> m_outline;
    QFutureWatcher<Detected> m_detecting;
    QFutureWatcher<QList<OutlineEntry>> m_outlining;
    QStackedWidget *m_stack;
    QLabel *m_status;
    KTextEditor::Document *m_document = nullptr;
    KTextEditor::View *m_view = nullptr;
    QTextBrowser *m_markdown = nullptr;
    FindBar *m_findBar;
    QTimer *m_outlineTimer;
    QPointer<QWidget> m_toolBar;
    QPointer<QWidget> m_sidePanel;
    QPointer<QListWidget> m_outlineList;
    QPointer<QLabel> m_info;
    QPointer<QToolButton> m_saveButton;
    QPointer<QToolButton> m_formattedButton;
    QPointer<QToolButton> m_wrapButton;
    bool m_formatted = false;
    bool m_failed = false;
};

#endif

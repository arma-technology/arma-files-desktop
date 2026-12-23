/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TABLE_VIEWER_H
#define TABLE_VIEWER_H

#include "../contentviewer.h"
#include "workbook.h"

#include <QFutureWatcher>
#include <QPointer>

class FindBar;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QTabBar;
class QTableView;
class QTimer;
class SheetModel;

/**
 * Spreadsheets (XLSX) and CSV/TSV tables to look at, ported from ARMA Files:
 * sheet tabs, column letters and row numbers, merged cells, bold and number
 * formats from the file. The selected cell shows its full content above the
 * table — long text in a narrow column is cut as in Excel.
 */
class TableViewer : public ContentViewer
{
    Q_OBJECT

public:
    explicit TableViewer(QWidget *parent = nullptr);
    ~TableViewer() override;

    static bool supports(const QString &fileName, const QString &mimeType);

    void openFile(const QUrl &url, const QString &mimeType) override;
    QWidget *toolBar() const override;

private:
    struct Loaded {
        Workbook book;
        QString error;
    };

    void setUp(Workbook book);
    void showError(const QString &error);
    void showSheet(int index);
    void updateCellLine();
    void search(const QString &text, bool backward = false, bool fromCurrent = false);
    void findMatches(const QString &text);

    /** A found cell. */
    struct Position {
        int sheet;
        int row;
        int column;
    };

    QUrl m_url;
    QString m_kind;
    Workbook m_book;
    QFutureWatcher<Loaded> m_loading;
    QStackedWidget *m_stack;
    QLabel *m_status;
    QWidget *m_content;
    QLabel *m_address;
    QLineEdit *m_cellText;
    QTableView *m_table;
    SheetModel *m_model;
    QTabBar *m_tabs;
    FindBar *m_findBar;
    QTimer *m_searchTimer; ///< Typing: the search waits for a pause.
    QString m_matchesText; ///< What m_matches were searched for.
    QList<Position> m_matches;
    QPointer<QWidget> m_toolBar;
};

#endif

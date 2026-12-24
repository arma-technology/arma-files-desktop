/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tableviewer.h"
#include "sheet/touchscroll.h"
#include "textviewer.h"

#include <KLocalizedString>

#include <QAbstractTableModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace
{
/** More spans than this make QTableView slow; the rest is shown unmerged. */
constexpr int MergeLimit = 5000;
}

class SheetModel : public QAbstractTableModel
{
public:
    using QAbstractTableModel::QAbstractTableModel;

    void setSheet(const WorkbookSheet *sheet)
    {
        beginResetModel();
        m_sheet = sheet;
        endResetModel();
    }

    const WorkbookCell *cell(int row, int column) const
    {
        if (!m_sheet || row < 0 || row >= m_sheet->rows.size()) {
            return nullptr;
        }
        const auto &cells = m_sheet->rows.at(row);
        return column >= 0 && column < cells.size() ? &cells.at(column) : nullptr;
    }

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() || !m_sheet ? 0 : int(m_sheet->rows.size());
    }

    int columnCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() || !m_sheet ? 0 : m_sheet->columns;
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        const WorkbookCell *value = cell(index.row(), index.column());
        if (!value || value->text.isEmpty()) {
            return {};
        }
        switch (role) {
        case Qt::DisplayRole:
            return value->text;
        case Qt::ToolTipRole:
            // Only long texts: a tool tip on every number is a nuisance.
            return value->text.size() > 20 ? value->text : QVariant();
        case Qt::TextAlignmentRole:
            return QVariant::fromValue(Qt::AlignVCenter | (value->numeric ? Qt::AlignRight : Qt::AlignLeft));
        case Qt::FontRole:
            if (value->bold) {
                QFont font;
                font.setBold(true);
                return font;
            }
            return {};
        default:
            return {};
        }
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole) {
            return {};
        }
        return orientation == Qt::Horizontal ? Workbook::columnName(section) : QString::number(section + 1);
    }

private:
    const WorkbookSheet *m_sheet = nullptr;
};

TableViewer::TableViewer(QWidget *parent)
    : ContentViewer(parent)
    , m_stack(new QStackedWidget(this))
    , m_status(new QLabel(this))
    , m_content(new QWidget(this))
    , m_address(new QLabel(m_content))
    , m_cellText(new QLineEdit(m_content))
    , m_table(new QTableView(m_content))
    , m_model(new SheetModel(this))
    , m_tabs(new QTabBar(m_content))
    , m_findBar(new FindBar(m_content))
    , m_searchTimer(new QTimer(this))
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_stack->addWidget(m_status);
    m_stack->addWidget(m_content);
    layout->addWidget(m_stack);

    // Address and full content of the selected cell, as the formula bar of a spreadsheet.
    auto cellLine = new QHBoxLayout;
    cellLine->setContentsMargins(6, 3, 6, 3);
    m_address->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("AAA0000000")));
    m_cellText->setReadOnly(true);
    m_cellText->setFrame(false);
    cellLine->addWidget(m_address);
    cellLine->addWidget(m_cellText, 1);

    m_table->setModel(m_model);
    m_table->setFrameShape(QFrame::NoFrame);
    TouchScroll::enable(m_table);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::ContiguousSelection);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideNone);
    m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_table->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 6);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    connect(m_table->selectionModel(), &QItemSelectionModel::currentChanged, this, &TableViewer::updateCellLine);

    m_tabs->setShape(QTabBar::RoundedSouth);
    m_tabs->setExpanding(false);
    m_tabs->setDocumentMode(true);
    connect(m_tabs, &QTabBar::currentChanged, this, &TableViewer::showSheet);

    auto contentLayout = new QVBoxLayout(m_content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);
    contentLayout->addLayout(cellLine);
    contentLayout->addWidget(m_table, 1);
    contentLayout->addWidget(m_findBar);
    contentLayout->addWidget(m_tabs);
    setFocusProxy(m_table);

    connect(&m_loading, &QFutureWatcher<Loaded>::finished, this, [this]() {
        Loaded loaded = m_loading.result();
        if (loaded.error.isEmpty()) {
            setUp(std::move(loaded.book));
        } else {
            showError(loaded.error);
        }
    });
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(200);
    connect(m_searchTimer, &QTimer::timeout, this, [this]() {
        search(m_findBar->text(), false, true);
    });
    connect(m_findBar, &FindBar::searchChanged, m_searchTimer, qOverload<>(&QTimer::start));
    connect(m_findBar, &FindBar::next, this, [this]() {
        search(m_findBar->text());
    });
    connect(m_findBar, &FindBar::previous, this, [this]() {
        search(m_findBar->text(), true);
    });
    connect(m_findBar, &FindBar::closed, this, [this]() {
        m_findBar->hide();
        m_table->setFocus();
    });
}

TableViewer::~TableViewer()
{
    // The reading thread does not touch the viewer, so nothing waits for it.
    m_table->setModel(nullptr);
    delete m_toolBar;
}

bool TableViewer::supports(const QString &fileName, const QString &mimeType)
{
    return Workbook::isSpreadsheet(fileName, mimeType);
}

void TableViewer::openFile(const QUrl &url, const QString &mimeType)
{
    m_url = url;
    const QString name = url.fileName();
    m_kind = name.mid(name.lastIndexOf(QLatin1Char('.')) + 1).toUpper();
    if (!url.isLocalFile()) {
        QMetaObject::invokeMethod(
            this,
            [this]() {
                showError(i18nc("@info", "Only local files can be shown."));
            },
            Qt::QueuedConnection);
        return;
    }
    m_status->setText(i18nc("@info", "Reading the file…"));
    const QString fileName = url.toLocalFile();
    m_loading.setFuture(QtConcurrent::run([fileName, mimeType]() {
        Loaded loaded;
        if (!Workbook::readFile(fileName, mimeType, &loaded.book, &loaded.error) && loaded.error.isEmpty()) {
            loaded.error = i18nc("@info", "The file cannot be read.");
        }
        return loaded;
    }));
}

void TableViewer::showError(const QString &error)
{
    m_status->setText(i18nc("@info", "The file cannot be shown here: %1", error));
    m_stack->setCurrentWidget(m_status);
    Q_EMIT loaded(false, error);
}

void TableViewer::setUp(Workbook book)
{
    m_book = std::move(book);
    m_stack->setCurrentWidget(m_content);
    for (const WorkbookSheet &sheet : std::as_const(m_book.sheets)) {
        m_tabs->addTab(sheet.name);
    }
    m_tabs->setVisible(m_book.sheets.size() > 1);
    // A tab bar that got its tabs while hidden does not tell the layout its new size.
    m_tabs->updateGeometry();

    m_toolBar = new QWidget;
    auto layout = new QHBoxLayout(m_toolBar);
    layout->setContentsMargins(0, 0, 0, 0);
    auto info = new QLabel(m_toolBar);
    info->setObjectName(QStringLiteral("FileInfoLabel"));
    QString details = i18ncp("@label", "%1 sheet", "%1 sheets", m_book.sheets.size());
    if (m_book.truncated) {
        details += QStringLiteral(" · ") + i18nc("@label", "only the beginning");
        info->setToolTip(i18nc("@info:tooltip", "The table is too large: only the first %1 rows are shown.", QLocale().toString(Workbook::MaxRows)));
    }
    info->setText(QStringLiteral("<b>%1</b> · %2").arg(m_kind.toHtmlEscaped(), details.toHtmlEscaped()));
    layout->addWidget(info);
    auto findButton = new QToolButton(m_toolBar);
    findButton->setIcon(QIcon::fromTheme(QStringLiteral("edit-find")));
    findButton->setToolTip(i18nc("@action:button", "Search"));
    findButton->setAutoRaise(true);
    connect(findButton, &QToolButton::clicked, m_findBar, &FindBar::open);
    layout->addWidget(findButton);

    new QShortcut(QKeySequence::Find, this, m_findBar, &FindBar::open, Qt::WidgetWithChildrenShortcut);
    new QShortcut(
        QKeySequence::FindNext,
        this,
        this,
        [this]() {
            m_findBar->text().isEmpty() ? m_findBar->open() : search(m_findBar->text());
        },
        Qt::WidgetWithChildrenShortcut);
    new QShortcut(
        QKeySequence::FindPrevious,
        this,
        this,
        [this]() {
            m_findBar->text().isEmpty() ? m_findBar->open() : search(m_findBar->text(), true);
        },
        Qt::WidgetWithChildrenShortcut);

    showSheet(0);
    Q_EMIT loaded(true, QString());
}

void TableViewer::showSheet(int index)
{
    if (index < 0 || index >= m_book.sheets.size()) {
        return;
    }
    const WorkbookSheet &sheet = m_book.sheets.at(index);
    m_table->clearSpans();
    m_model->setSheet(&sheet);
    // Widths in characters, as Excel keeps them; hidden columns have zero.
    const int character = fontMetrics().horizontalAdvance(QLatin1Char('0'));
    for (int column = 0; column < sheet.columns; ++column) {
        const double width = column < sheet.widths.size() ? sheet.widths.at(column) : 8.43;
        if (width <= 0) {
            m_table->setColumnHidden(column, true);
        } else {
            m_table->setColumnHidden(column, false);
            m_table->setColumnWidth(column, int(width * character) + 10);
        }
    }
    int merges = 0;
    for (const WorkbookMerge &merge : sheet.merges) {
        if (merges++ == MergeLimit) {
            break;
        }
        if (merge.firstRow < sheet.rows.size() && merge.firstColumn < sheet.columns) {
            const int rows = std::min(merge.lastRow, int(sheet.rows.size()) - 1) - merge.firstRow + 1;
            const int columns = std::min(merge.lastColumn, sheet.columns - 1) - merge.firstColumn + 1;
            if (rows > 1 || columns > 1) {
                m_table->setSpan(merge.firstRow, merge.firstColumn, rows, columns);
            }
        }
    }
    m_table->setCurrentIndex(m_model->index(0, 0));
    m_table->scrollToTop();
    updateCellLine();
    if (m_tabs->currentIndex() != index) {
        m_tabs->setCurrentIndex(index);
    }
}

void TableViewer::updateCellLine()
{
    const QModelIndex current = m_table->currentIndex();
    if (!current.isValid()) {
        m_address->clear();
        m_cellText->clear();
        return;
    }
    m_address->setText(Workbook::columnName(current.column()) + QString::number(current.row() + 1));
    const WorkbookCell *cell = m_model->cell(current.row(), current.column());
    m_cellText->setText(cell ? cell->text : QString());
    m_cellText->setCursorPosition(0);
}

void TableViewer::findMatches(const QString &text)
{
    // The next and the previous match of the same text do not search again;
    // the table does not change.
    if (m_matchesText == text) {
        return;
    }
    m_matchesText = text;
    m_matches.clear();
    // Across all sheets, cell by cell in rows.
    for (int s = 0; s < m_book.sheets.size(); ++s) {
        const auto &rows = m_book.sheets.at(s).rows;
        for (int r = 0; r < rows.size(); ++r) {
            const auto &cells = rows.at(r);
            for (int c = 0; c < cells.size(); ++c) {
                if (cells.at(c).text.contains(text, Qt::CaseInsensitive)) {
                    m_matches.append({s, r, c});
                }
            }
        }
    }
}

void TableViewer::search(const QString &text, bool backward, bool fromCurrent)
{
    m_searchTimer->stop();
    if (text.isEmpty()) {
        m_findBar->setResult(QString(), true);
        return;
    }
    findMatches(text);
    const QList<Position> &matches = m_matches;
    if (matches.isEmpty()) {
        m_findBar->setResult(i18nc("@info", "Not found"), false);
        return;
    }
    // From the current cell, around the end.
    const QModelIndex current = m_table->currentIndex();
    const Position here{m_tabs->currentIndex(), current.isValid() ? current.row() : 0, current.isValid() ? current.column() : -1};
    auto before = [](const Position &a, const Position &b) {
        return std::tie(a.sheet, a.row, a.column) < std::tie(b.sheet, b.row, b.column);
    };
    auto same = [](const Position &a, const Position &b) {
        return a.sheet == b.sheet && a.row == b.row && a.column == b.column;
    };
    qsizetype found = -1;
    if (backward) {
        for (qsizetype i = matches.size() - 1; i >= 0; --i) {
            if (before(matches.at(i), here)) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            found = matches.size() - 1;
        }
    } else {
        for (qsizetype i = 0; i < matches.size(); ++i) {
            if (before(here, matches.at(i)) || (fromCurrent && same(here, matches.at(i)))) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            found = 0;
        }
    }
    const Position &match = matches.at(found);
    if (match.sheet != m_tabs->currentIndex()) {
        showSheet(match.sheet);
    }
    const QModelIndex index = m_model->index(match.row, match.column);
    m_table->setCurrentIndex(index);
    m_table->scrollTo(index, QAbstractItemView::PositionAtCenter);
    m_findBar->setResult(i18nc("@info match number", "%1 of %2", found + 1, matches.size()), true);
}

QWidget *TableViewer::toolBar() const
{
    return m_toolBar;
}

#include "moc_tableviewer.cpp"

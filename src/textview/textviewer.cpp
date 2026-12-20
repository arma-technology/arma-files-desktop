/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "textviewer.h"
#include "sheet/touchscroll.h"

#include "config-dolphin.h"

#include <KLocalizedString>

#if HAVE_SYNTAX_HIGHLIGHTING
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>
#endif

#include <QAbstractTextDocumentLayout>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace
{
/** Colouring a whole file takes a while; beyond this the text stays plain. */
constexpr qint64 HighlightLimit = 1024 * 1024;
/** More marked matches than this make scrolling slow and tell nothing more. */
constexpr int MarkedMatchLimit = 2000;

class LineNumberArea : public QWidget
{
public:
    explicit LineNumberArea(CodeView *view)
        : QWidget(view)
        , m_view(view)
    {
    }

    QSize sizeHint() const override
    {
        return {m_view->lineNumberAreaWidth(), 0};
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        m_view->paintLineNumbers(event);
    }

private:
    CodeView *m_view;
};

QToolButton *toolButton(const QString &icon, const QString &text, QWidget *parent)
{
    auto button = new QToolButton(parent);
    button->setIcon(QIcon::fromTheme(icon));
    button->setText(text);
    button->setToolTip(text);
    button->setAutoRaise(true);
    return button;
}

/**
 * Markdown as Qt reads it has no air between blocks and code looks like the
 * rest of the text; spacing, a fixed font and a background make it readable.
 */
void styleMarkdown(QTextDocument *document, const QPalette &colors)
{
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QTextCursor cursor(document);
    cursor.beginEditBlock();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        QTextBlockFormat format = block.blockFormat();
        const bool code = format.hasProperty(QTextFormat::BlockCodeFence) || format.nonBreakableLines();
        if (format.headingLevel() > 0) {
            format.setTopMargin(format.headingLevel() <= 2 ? 18 : 12);
            format.setBottomMargin(6);
        } else if (code) {
            format.setBackground(colors.color(QPalette::AlternateBase));
            format.setLeftMargin(8);
            format.setRightMargin(8);
        } else if (!block.textList()) {
            format.setBottomMargin(8);
        }
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
        // Fixed-pitch spans (`code`) in the fixed font.
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (fragment.isValid() && (code || fragment.charFormat().fontFixedPitch())) {
                QTextCharFormat charFormat;
                charFormat.setFontFamilies({fixed.family()});
                if (!code) {
                    charFormat.setBackground(colors.color(QPalette::AlternateBase));
                }
                cursor.setPosition(fragment.position());
                cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
                cursor.mergeCharFormat(charFormat);
            }
        }
    }
    cursor.endEditBlock();
}

#if HAVE_SYNTAX_HIGHLIGHTING
KSyntaxHighlighting::Repository &repository()
{
    static KSyntaxHighlighting::Repository repository;
    return repository;
}
#endif
}

// ---------------------------------------------------------------------------

CodeView::CodeView(QWidget *parent)
    : QPlainTextEdit(parent)
    , m_lineNumbers(new LineNumberArea(this))
{
    TouchScroll::enable(this);
    setReadOnly(true);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setFrameShape(QFrame::NoFrame);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeView::updateMargin);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &rect, int dy) {
        if (dy) {
            m_lineNumbers->scroll(0, dy);
        } else {
            m_lineNumbers->update(0, rect.y(), m_lineNumbers->width(), rect.height());
        }
    });
    updateMargin();
}

int CodeView::lineNumberAreaWidth() const
{
    const int digits = std::max(3, int(QString::number(blockCount()).size()));
    return fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + 16;
}

void CodeView::updateMargin()
{
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
}

void CodeView::resizeEvent(QResizeEvent *event)
{
    QPlainTextEdit::resizeEvent(event);
    const QRect area = contentsRect();
    m_lineNumbers->setGeometry(area.left(), area.top(), lineNumberAreaWidth(), area.height());
}

void CodeView::paintLineNumbers(QPaintEvent *event)
{
    QPainter painter(m_lineNumbers);
    const QPalette colors = palette();
    painter.fillRect(event->rect(), colors.color(QPalette::AlternateBase));
    painter.setFont(font());
    const int current = textCursor().blockNumber();

    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int width = m_lineNumbers->width() - 8;
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            QColor color = colors.color(QPalette::PlaceholderText);
            if (block.blockNumber() == current) {
                color = colors.color(QPalette::Text);
            }
            painter.setPen(color);
            painter.drawText(0, top, width, fontMetrics().height(), Qt::AlignRight, QString::number(block.blockNumber() + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
    }
}

void CodeView::goToLine(int line)
{
    const QTextBlock block = document()->findBlockByNumber(line);
    if (!block.isValid()) {
        return;
    }
    // To the end first, so that the line comes in at the top.
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    setTextCursor(QTextCursor(block));
    ensureCursorVisible();
}

// ---------------------------------------------------------------------------

FindBar::FindBar(QWidget *parent)
    : QWidget(parent)
    , m_field(new QLineEdit(this))
    , m_result(new QLabel(this))
{
    auto layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 3, 3, 3);
    m_field->setPlaceholderText(i18nc("@info:placeholder", "Search in the file…"));
    m_field->setClearButtonEnabled(true);
    m_field->installEventFilter(this);
    auto previousButton = toolButton(QStringLiteral("go-up-search"), i18nc("@action:button", "Previous Match"), this);
    auto nextButton = toolButton(QStringLiteral("go-down-search"), i18nc("@action:button", "Next Match"), this);
    auto closeButton = toolButton(QStringLiteral("dialog-close"), i18nc("@action:button", "Close Search"), this);
    layout->addWidget(m_field, 1);
    layout->addWidget(m_result);
    layout->addWidget(previousButton);
    layout->addWidget(nextButton);
    layout->addWidget(closeButton);
    connect(m_field, &QLineEdit::textChanged, this, &FindBar::searchChanged);
    connect(m_field, &QLineEdit::returnPressed, this, &FindBar::next);
    connect(previousButton, &QToolButton::clicked, this, &FindBar::previous);
    connect(nextButton, &QToolButton::clicked, this, &FindBar::next);
    connect(closeButton, &QToolButton::clicked, this, &FindBar::closed);
    hide();
}

QString FindBar::text() const
{
    return isVisible() ? m_field->text() : QString();
}

void FindBar::open()
{
    show();
    m_field->setFocus();
    m_field->selectAll();
}

void FindBar::setResult(const QString &result, bool found)
{
    m_result->setText(result);
    QPalette colors = m_field->palette();
    colors.setColor(QPalette::Base, found || m_field->text().isEmpty() ? palette().color(QPalette::Base) : QColor(255, 102, 102, 90));
    m_field->setPalette(colors);
}

bool FindBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_field && event->type() == QEvent::KeyPress) {
        const auto key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            Q_EMIT closed();
            return true;
        }
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && key->modifiers() & Qt::ShiftModifier) {
            Q_EMIT previous();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------------------

TextViewer::TextViewer(QWidget *parent)
    : ContentViewer(parent)
    , m_stack(new QStackedWidget(this))
    , m_status(new QLabel(this))
    , m_code(new CodeView(this))
    , m_findBar(new FindBar(this))
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_stack->addWidget(m_status);
    m_stack->addWidget(m_code);
    layout->addWidget(m_stack, 1);
    layout->addWidget(m_findBar);
    setFocusProxy(m_code);

    connect(&m_loading, &QFutureWatcher<Loaded>::finished, this, [this]() {
        const Loaded loaded = m_loading.result();
        if (loaded.error.isEmpty()) {
            setUp(loaded);
        } else {
            showError(loaded.error);
        }
    });
    connect(m_findBar, &FindBar::searchChanged, this, [this](const QString &text) {
        search(text, false, true);
    });
    connect(m_findBar, &FindBar::next, this, [this]() {
        search(m_findBar->text());
    });
    connect(m_findBar, &FindBar::previous, this, [this]() {
        search(m_findBar->text(), true);
    });
    connect(m_findBar, &FindBar::closed, this, &TextViewer::closeSearch);
}

TextViewer::~TextViewer()
{
    m_loading.waitForFinished();
    delete m_sidePanel;
    delete m_toolBar;
}

bool TextViewer::supports(const QString &fileName, const QString &mimeType)
{
    return TextProfile::isTextFile(fileName, mimeType);
}

void TextViewer::openFile(const QUrl &url, const QString &mimeType)
{
    Q_UNUSED(mimeType)
    m_url = url;
    m_profile = TextProfile::of(url.fileName());
    if (!url.isLocalFile()) {
        // Queued, so that the host is connected to loaded() by then.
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
    const TextProfile profile = m_profile;
    m_loading.setFuture(QtConcurrent::run([fileName, profile]() {
        Loaded loaded;
        if (TextReader::readFile(fileName, &loaded.document, &loaded.error)) {
            loaded.outline = TextOutline::of(loaded.document.text, profile);
        }
        return loaded;
    }));
}

void TextViewer::showError(const QString &error)
{
    m_status->setText(i18nc("@info", "The file cannot be shown here: %1", error));
    m_stack->setCurrentWidget(m_status);
    Q_EMIT loaded(false, error);
}

void TextViewer::setUp(const Loaded &result)
{
    m_document = result.document;
    m_outline = result.outline;

    m_code->setLineWrapMode(m_profile.kind == TextProfile::Kind::Plain && !m_profile.code ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    m_code->setPlainText(m_document.text);
    m_code->moveCursor(QTextCursor::Start);

#if HAVE_SYNTAX_HIGHLIGHTING
    if (m_document.totalBytes <= HighlightLimit && (m_profile.code || m_profile.kind == TextProfile::Kind::Markdown)) {
        KSyntaxHighlighting::Definition definition = repository().definitionForFileName(m_url.fileName());
        if (definition.isValid()) {
            auto highlighter = new KSyntaxHighlighting::SyntaxHighlighter(this);
            highlighter->setTheme(repository().themeForPalette(palette()));
            highlighter->setDefinition(definition);
            highlighter->setDocument(m_code->document());
            m_highlighter = highlighter;
        }
    }
#endif

    if (m_profile.kind == TextProfile::Kind::Markdown) {
        m_markdown = new QTextBrowser(this);
        m_markdown->setFrameShape(QFrame::NoFrame);
        TouchScroll::enable(m_markdown);
        m_markdown->setOpenExternalLinks(true);
        m_markdown->document()->setDocumentMargin(24);
        // Pictures next to the file are found by their relative paths.
        m_markdown->setSearchPaths({QFileInfo(m_url.toLocalFile()).absolutePath()});
        m_markdown->setMarkdown(m_document.text);
        styleMarkdown(m_markdown->document(), palette());
        m_stack->addWidget(m_markdown);
    }

    m_toolBar = createToolBar();
    if (!m_outline.isEmpty()) {
        m_sidePanel = createOutline();
    }
    setFormatted(m_markdown);

    new QShortcut(QKeySequence::Find, this, this, &TextViewer::openSearch, Qt::WidgetWithChildrenShortcut);
    new QShortcut(
        QKeySequence::FindNext,
        this,
        this,
        [this]() {
            m_findBar->text().isEmpty() ? openSearch() : search(m_findBar->text());
        },
        Qt::WidgetWithChildrenShortcut);
    new QShortcut(
        QKeySequence::FindPrevious,
        this,
        this,
        [this]() {
            m_findBar->text().isEmpty() ? openSearch() : search(m_findBar->text(), true);
        },
        Qt::WidgetWithChildrenShortcut);

    Q_EMIT loaded(true, QString());
}

QWidget *TextViewer::createToolBar()
{
    auto bar = new QWidget;
    auto layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);

    const QString label = m_profile.label.isEmpty() ? i18nc("@label kind of file", "Text") : m_profile.label;
    QString details = i18ncp("@label", "%1 line", "%1 lines", m_document.lineCount) + QStringLiteral(" · ") + m_document.encoding;
    if (m_document.truncated) {
        details += QStringLiteral(" · ") + i18nc("@label", "only the beginning, %1 of %2", QLocale().formattedDataSize(TextReader::DefaultLimit), QLocale().formattedDataSize(m_document.totalBytes));
    }
    auto info = new QLabel(QStringLiteral("<b>%1</b> · %2").arg(label.toHtmlEscaped(), details.toHtmlEscaped()), bar);
    info->setToolTip(i18nc("@info:tooltip", "Kind of file, number of lines and the encoding the text was read in"));
    layout->addWidget(info);

    if (m_markdown) {
        m_formattedButton = toolButton(QStringLiteral("format-text-code"), i18nc("@action:button", "Source"), bar);
        m_formattedButton->setToolTip(i18nc("@info:tooltip", "Show the Markdown source instead of the formatted text"));
        m_formattedButton->setCheckable(true);
        m_formattedButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        connect(m_formattedButton, &QToolButton::toggled, this, [this](bool source) {
            setFormatted(!source);
        });
        layout->addWidget(m_formattedButton);
    }

    m_wrapButton = toolButton(QStringLiteral("format-text-wrap"), i18nc("@action:button", "Wrap Lines"), bar);
    if (m_wrapButton->icon().isNull()) {
        m_wrapButton->setIcon(QIcon::fromTheme(QStringLiteral("text-wrap")));
    }
    m_wrapButton->setCheckable(true);
    m_wrapButton->setChecked(m_code->lineWrapMode() != QPlainTextEdit::NoWrap);
    connect(m_wrapButton, &QToolButton::toggled, this, [this](bool wrap) {
        m_code->setLineWrapMode(wrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    });
    layout->addWidget(m_wrapButton);

    auto findButton = toolButton(QStringLiteral("edit-find"), i18nc("@action:button", "Search"), bar);
    connect(findButton, &QToolButton::clicked, this, &TextViewer::openSearch);
    layout->addWidget(findButton);
    return bar;
}

QWidget *TextViewer::createOutline()
{
    auto panel = new QWidget;
    auto layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto title = new QLabel(m_profile.kind == TextProfile::Kind::Markdown ? i18nc("@title:group", "Contents") : i18nc("@title:group", "Declarations"), panel);
    title->setContentsMargins(8, 6, 8, 6);
    QFont font = title->font();
    font.setBold(true);
    title->setFont(font);
    auto list = new QListWidget(panel);
    list->setFrameShape(QFrame::NoFrame);
    TouchScroll::enable(list);
    list->setTextElideMode(Qt::ElideRight);
    for (const OutlineEntry &entry : std::as_const(m_outline)) {
        auto item = new QListWidgetItem(QString(2 * (entry.level - 1), QLatin1Char(' ')) + entry.title, list);
        item->setToolTip(i18nc("@info:tooltip", "%1 — line %2", entry.title, entry.line + 1));
        if (entry.level == 1 && m_profile.kind == TextProfile::Kind::Markdown) {
            QFont bold = item->font();
            bold.setBold(true);
            item->setFont(bold);
        }
    }
    connect(list, &QListWidget::itemActivated, this, [this, list](QListWidgetItem *item) {
        goToEntry(list->row(item));
    });
    connect(list, &QListWidget::itemClicked, this, [this, list](QListWidgetItem *item) {
        goToEntry(list->row(item));
    });
    layout->addWidget(title);
    layout->addWidget(list, 1);
    return panel;
}

void TextViewer::setFormatted(bool formatted)
{
    const bool markdown = formatted && m_markdown;
    m_stack->setCurrentWidget(markdown ? static_cast<QWidget *>(m_markdown) : m_code);
    setFocusProxy(m_stack->currentWidget());
    if (m_wrapButton) {
        // Formatted text always wraps.
        m_wrapButton->setEnabled(!markdown);
    }
    if (m_formattedButton && m_formattedButton->isChecked() == markdown) {
        const QSignalBlocker blocker(m_formattedButton);
        m_formattedButton->setChecked(!markdown);
    }
    if (m_findBar->isVisible()) {
        search(m_findBar->text(), false, true);
    }
}

void TextViewer::goToEntry(int index)
{
    if (index < 0 || index >= m_outline.size()) {
        return;
    }
    const OutlineEntry &entry = m_outline.at(index);
    if (m_markdown && m_stack->currentWidget() == m_markdown) {
        // The heading in the formatted text: the one with the same title,
        // otherwise the one with the same number.
        QTextBlock byNumber;
        int number = 0;
        for (QTextBlock block = m_markdown->document()->begin(); block.isValid(); block = block.next()) {
            if (block.blockFormat().headingLevel() == 0) {
                continue;
            }
            if (block.text().trimmed() == entry.title) {
                byNumber = block;
                break;
            }
            if (number++ == index) {
                byNumber = block;
            }
        }
        if (byNumber.isValid()) {
            QScrollBar *bar = m_markdown->verticalScrollBar();
            const QRectF rect = m_markdown->document()->documentLayout()->blockBoundingRect(byNumber);
            bar->setValue(int(rect.top()));
            m_markdown->setTextCursor(QTextCursor(byNumber));
        }
        return;
    }
    m_code->goToLine(entry.line);
    m_code->setFocus();
}

void TextViewer::openSearch()
{
    if (!m_toolBar) {
        return;
    }
    m_findBar->open();
    if (!m_findBar->text().isEmpty()) {
        search(m_findBar->text(), false, true);
    }
}

void TextViewer::closeSearch()
{
    m_findBar->hide();
    m_code->setExtraSelections({});
    if (m_markdown) {
        m_markdown->setExtraSelections({});
    }
    m_stack->currentWidget()->setFocus();
}

void TextViewer::search(const QString &text, bool backward, bool fromStart)
{
    const bool markdown = m_markdown && m_stack->currentWidget() == m_markdown;
    QTextDocument *document = markdown ? m_markdown->document() : m_code->document();
    const QTextCursor current = markdown ? m_markdown->textCursor() : m_code->textCursor();
    highlightMatches(text);
    if (text.isEmpty()) {
        m_findBar->setResult(QString(), true);
        return;
    }
    QTextDocument::FindFlags flags;
    if (backward) {
        flags |= QTextDocument::FindBackward;
    }
    QTextCursor start = current;
    if (fromStart) {
        // Typing searches again from where the selection begins, so the match
        // grows with the text instead of jumping to the next one.
        start.setPosition(current.selectionStart());
    }
    QTextCursor found = document->find(text, start, flags);
    if (found.isNull()) {
        // Around the end (or the beginning).
        QTextCursor edge(document);
        edge.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
        found = document->find(text, edge, flags);
    }
    if (found.isNull()) {
        m_findBar->setResult(i18nc("@info", "Not found"), false);
        return;
    }
    if (markdown) {
        m_markdown->setTextCursor(found);
        m_markdown->ensureCursorVisible();
    } else {
        m_code->setTextCursor(found);
        m_code->centerCursor();
    }
    // Number of the match among all of them.
    int total = 0;
    int index = 0;
    for (QTextCursor cursor = document->find(text, 0); !cursor.isNull(); cursor = document->find(text, cursor)) {
        ++total;
        if (cursor.selectionStart() <= found.selectionStart()) {
            index = total;
        }
    }
    m_findBar->setResult(i18nc("@info match number", "%1 of %2", index, total), true);
}

void TextViewer::highlightMatches(const QString &text)
{
    const bool markdown = m_markdown && m_stack->currentWidget() == m_markdown;
    QTextDocument *document = markdown ? m_markdown->document() : m_code->document();
    QList<QTextEdit::ExtraSelection> selections;
    if (!text.isEmpty()) {
        QTextCharFormat format;
        QColor color = palette().color(QPalette::Highlight);
        color.setAlpha(70);
        format.setBackground(color);
        for (QTextCursor cursor = document->find(text, 0); !cursor.isNull() && selections.size() < MarkedMatchLimit; cursor = document->find(text, cursor)) {
            selections.append({cursor, format});
        }
    }
    if (markdown) {
        m_markdown->setExtraSelections(selections);
    } else {
        m_code->setExtraSelections(selections);
    }
}

QWidget *TextViewer::sidePanel() const
{
    return m_sidePanel;
}

QWidget *TextViewer::toolBar() const
{
    return m_toolBar;
}

#include "moc_textviewer.cpp"

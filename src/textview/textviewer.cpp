/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "textviewer.h"
#include "sheet/touchscroll.h"
#include "sheet/wrappedlist.h"

#include <KActionCollection>
#include <KLocalizedString>
#include <KProtocolManager>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/View>

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace
{
/** More marked matches than this make scrolling slow and tell nothing more. */
constexpr int MarkedMatchLimit = 2000;
/** Longer texts are searched for declarations and headings on a thread. */
constexpr qsizetype BackgroundOutlineSize = 200'000;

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
    , m_findBar(new FindBar(this))
    , m_outlineTimer(new QTimer(this))
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_stack->addWidget(m_status);
    layout->addWidget(m_stack, 1);
    layout->addWidget(m_findBar);

    // The outline follows the editing, but not at every key.
    m_outlineTimer->setSingleShot(true);
    m_outlineTimer->setInterval(800);
    connect(m_outlineTimer, &QTimer::timeout, this, [this]() {
        updateOutline();
        updateInfo();
    });

    connect(&m_outlining, &QFutureWatcher<QList<OutlineEntry>>::finished, this, [this]() {
        // No result: the reading was called off for a text that got short.
        if (m_outlining.future().resultCount() > 0) {
            showOutline(m_outlining.result());
        }
    });
    connect(&m_detecting, &QFutureWatcher<Detected>::finished, this, [this]() {
        const Detected detected = m_detecting.result();
        if (detected.error.isEmpty()) {
            setUp(detected.encoding);
        } else {
            showError(detected.error);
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
    connect(m_findBar, &FindBar::closed, this, [this]() {
        m_findBar->hide();
        if (m_markdown) {
            m_markdown->setExtraSelections({});
        }
        m_stack->currentWidget()->setFocus();
    });
}

TextViewer::~TextViewer()
{
    // The threads do not touch the viewer, so nothing waits for them.
    delete m_sidePanel;
    delete m_toolBar;
    // The view before its document.
    delete m_view;
    delete m_document;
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
    m_status->setText(i18nc("@info", "Reading the file…"));
    if (!url.isLocalFile()) {
        // Inside an archive or on the network: the editor reads it through
        // KIO and recognises the encoding itself.
        QMetaObject::invokeMethod(
            this,
            [this]() {
                setUp(QString());
            },
            Qt::QueuedConnection);
        return;
    }
    // Our own recognition first: the one of the editor takes CP1250 files
    // from Polish Windows for something else.
    const QString fileName = url.toLocalFile();
    m_detecting.setFuture(QtConcurrent::run([fileName]() {
        Detected detected;
        TextReader::detectEncoding(fileName, &detected.encoding, &detected.error);
        return detected;
    }));
}

void TextViewer::showError(const QString &error)
{
    // The editor may tell about one failure twice.
    if (m_failed) {
        return;
    }
    m_failed = true;
    m_status->setText(i18nc("@info", "The file cannot be shown here: %1", error));
    m_stack->setCurrentWidget(m_status);
    Q_EMIT loaded(false, error);
}

void TextViewer::setUp(const QString &encoding)
{
    KTextEditor::Editor *editor = KTextEditor::Editor::instance();
    if (!editor) {
        showError(i18nc("@info", "The text editor of KDE is not installed."));
        return;
    }
    m_document = editor->createDocument(nullptr);
    if (!encoding.isEmpty()) {
        m_document->setEncoding(encoding);
    }
    connect(m_document, &KTextEditor::Document::textChanged, m_outlineTimer, qOverload<>(&QTimer::start));
    connect(m_document, &KTextEditor::Document::modifiedChanged, this, [this]() {
        if (m_saveButton) {
            m_saveButton->setEnabled(m_document->isReadWrite() && m_document->isModified());
        }
    });
    // Loading is asynchronous for files read through KIO.
    connect(m_document, &KParts::ReadOnlyPart::completed, this, &TextViewer::documentLoaded, Qt::SingleShotConnection);
    connect(
        m_document,
        &KParts::ReadOnlyPart::canceled,
        this,
        [this](const QString &error) {
            showError(error.isEmpty() ? i18nc("@info", "The file cannot be read.") : error);
        },
        Qt::SingleShotConnection);
    if (!m_document->openUrl(m_url)) {
        showError(i18nc("@info", "The file cannot be read."));
    }
}

void TextViewer::documentLoaded()
{
    m_encoding = m_document->encoding();
    // Archives and read-only places cannot take the changes back.
    bool writable = KProtocolManager::supportsWriting(m_url);
    if (m_url.isLocalFile()) {
        writable = QFileInfo(m_url.toLocalFile()).isWritable();
    }
    m_document->setReadWrite(writable);

    m_view = m_document->createView(m_stack);
    m_view->setStatusBarEnabled(false);
    m_view->setConfigValue(QStringLiteral("line-numbers"), true);
    m_view->setConfigValue(QStringLiteral("icon-bar"), false);
    m_view->setConfigValue(QStringLiteral("scrollbar-minimap"), false);
    // Prose wraps, code and data keep their lines.
    m_view->setConfigValue(QStringLiteral("dynamic-word-wrap"), m_profile.kind == TextProfile::Kind::Markdown || (m_profile.kind == TextProfile::Kind::Plain && !m_profile.code));
    m_stack->addWidget(m_view);
    // A finger scrolls the text (on a tablet), a tap places the cursor.
    QScrollBar *vertical = nullptr;
    QScrollBar *horizontal = nullptr;
    const auto bars = m_view->findChildren<QScrollBar *>();
    for (QScrollBar *bar : bars) {
        (bar->orientation() == Qt::Vertical ? vertical : horizontal) = bar;
    }
    if (QWidget *text = m_view->focusProxy()) {
        // The editor scrolls by whole rows; the text and its line numbers are
        // shifted by the rest, so the finger moves it smoothly.
        TouchScroll::Rows rows;
        rows.moving.append(text);
        const auto children = m_view->findChildren<QWidget *>();
        for (QWidget *child : children) {
            if (qstrcmp(child->metaObject()->className(), "KateIconBorder") == 0) {
                rows.moving.append(child);
            }
        }
        rows.height = [view = QPointer<KTextEditor::View>(m_view)]() -> qreal {
            if (!view) {
                return 0;
            }
            // The smallest step between the first lines on the screen: a long
            // line wrapped into several rows takes more.
            const int first = view->firstDisplayedLine();
            int height = 0;
            for (int line = first; line < first + 6; ++line) {
                const int top = view->cursorToCoordinate(KTextEditor::Cursor(line, 0)).y();
                const int next = view->cursorToCoordinate(KTextEditor::Cursor(line + 1, 0)).y();
                if (top >= 0 && next > top && (height == 0 || next - top < height)) {
                    height = next - top;
                }
            }
            return height;
        };
        TouchScroll::enable(text, vertical, horizontal, rows);
    }

    if (m_profile.kind == TextProfile::Kind::Markdown) {
        m_markdown = new QTextBrowser(this);
        m_markdown->setFrameShape(QFrame::NoFrame);
        TouchScroll::enable(m_markdown);
        m_markdown->setOpenExternalLinks(true);
        m_markdown->document()->setDocumentMargin(24);
        if (m_url.isLocalFile()) {
            // Pictures next to the file are found by their relative paths.
            m_markdown->setSearchPaths({QFileInfo(m_url.toLocalFile()).absolutePath()});
        }
        m_stack->addWidget(m_markdown);
        new QShortcut(QKeySequence::Find, m_markdown, this, &TextViewer::openSearch, Qt::WidgetWithChildrenShortcut);
        new QShortcut(
            QKeySequence::FindNext,
            m_markdown,
            this,
            [this]() {
                m_findBar->text().isEmpty() ? openSearch() : search(m_findBar->text());
            },
            Qt::WidgetWithChildrenShortcut);
    }

    m_toolBar = createToolBar();
    updateOutline();
    updateInfo();
    setFormatted(m_markdown);
    Q_EMIT loaded(true, QString());
}

QWidget *TextViewer::createToolBar()
{
    auto bar = new QWidget;
    auto layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);

    m_info = new QLabel(bar);
    m_info->setObjectName(QStringLiteral("FileInfoLabel"));
    m_info->setToolTip(i18nc("@info:tooltip", "Kind of file, number of lines and the encoding the text was read in"));
    layout->addWidget(m_info);

    if (m_markdown) {
        m_formattedButton = toolButton(QStringLiteral("document-edit"), i18nc("@action:button", "Edit"), bar);
        m_formattedButton->setToolTip(i18nc("@info:tooltip", "Edit the Markdown source instead of showing the formatted text"));
        m_formattedButton->setCheckable(true);
        m_formattedButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        connect(m_formattedButton, &QToolButton::toggled, this, [this](bool source) {
            setFormatted(!source);
        });
        layout->addWidget(m_formattedButton);
    }

    if (m_document->isReadWrite()) {
        m_saveButton = toolButton(QStringLiteral("document-save"), i18nc("@action:button", "Save"), bar);
        m_saveButton->setToolTip(i18nc("@info:tooltip", "Save the changes into the file (Ctrl+S)"));
        m_saveButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_saveButton->setEnabled(false);
        connect(m_saveButton, &QToolButton::clicked, this, &TextViewer::save);
        layout->addWidget(m_saveButton);
    }

    m_wrapButton = toolButton(QStringLiteral("format-text-wrap"), i18nc("@action:button", "Wrap Lines"), bar);
    if (m_wrapButton->icon().isNull()) {
        m_wrapButton->setIcon(QIcon::fromTheme(QStringLiteral("text-wrap")));
    }
    m_wrapButton->setCheckable(true);
    m_wrapButton->setChecked(m_view->configValue(QStringLiteral("dynamic-word-wrap")).toBool());
    connect(m_wrapButton, &QToolButton::toggled, this, [this](bool wrap) {
        m_view->setConfigValue(QStringLiteral("dynamic-word-wrap"), wrap);
    });
    layout->addWidget(m_wrapButton);

    auto findButton = toolButton(QStringLiteral("edit-find"), i18nc("@action:button", "Search"), bar);
    connect(findButton, &QToolButton::clicked, this, &TextViewer::openSearch);
    layout->addWidget(findButton);
    return bar;
}

void TextViewer::updateInfo()
{
    if (!m_info) {
        return;
    }
    const QString label = m_profile.label.isEmpty() ? i18nc("@label kind of file", "Text") : m_profile.label;
    QString details = i18ncp("@label", "%1 line", "%1 lines", m_document->lines()) + QStringLiteral(" · ") + m_encoding;
    if (!m_document->isReadWrite()) {
        details += QStringLiteral(" · ") + i18nc("@label", "read-only");
    }
    m_info->setText(QStringLiteral("<b>%1</b> · %2").arg(label.toHtmlEscaped(), details.toHtmlEscaped()));
}

void TextViewer::updateOutline()
{
    if (!m_profile.outlineable()) {
        return;
    }
    const QString text = m_document->text();
    if (text.size() < BackgroundOutlineSize) {
        m_outlining.setFuture({});
        showOutline(TextOutline::of(text, m_profile));
    } else {
        m_outlining.setFuture(QtConcurrent::run([text, profile = m_profile]() {
            return TextOutline::of(text, profile);
        }));
    }
}

void TextViewer::showOutline(const QList<OutlineEntry> &outline)
{
    m_outline = outline;
    if (!m_sidePanel) {
        if (m_outline.isEmpty()) {
            return;
        }
        // Created once; it stays (maybe empty) while the text is edited, so the
        // window does not switch panels under the user's hands.
        m_sidePanel = new QWidget;
        m_sidePanel->setObjectName(QStringLiteral("OutlinePanel"));
        auto layout = new QVBoxLayout(m_sidePanel);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto title = new QLabel(m_profile.kind == TextProfile::Kind::Markdown ? i18nc("@title:group", "Contents") : i18nc("@title:group", "Declarations"),
                                m_sidePanel);
        title->setContentsMargins(8, 6, 8, 6);
        QFont font = title->font();
        font.setBold(true);
        title->setFont(font);
        m_outlineList = new QListWidget(m_sidePanel);
        m_outlineList->setFrameShape(QFrame::NoFrame);
        TouchScroll::enable(m_outlineList);
        WrappedListDelegate::enable(m_outlineList);
        connect(m_outlineList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
            goToEntry(m_outlineList->row(item));
        });
        connect(m_outlineList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            goToEntry(m_outlineList->row(item));
        });
        layout->addWidget(title);
        layout->addWidget(m_outlineList, 1);
        if (m_toolBar) {
            // Not the first time: the panel is new, the window has to know.
            Q_EMIT sidePanelChanged();
        }
    }
    const int row = m_outlineList->currentRow();
    m_outlineList->clear();
    for (const OutlineEntry &entry : std::as_const(m_outline)) {
        auto item = new QListWidgetItem(entry.title, m_outlineList);
        item->setData(WrappedListDelegate::LevelRole, entry.level - 1);
        item->setToolTip(i18nc("@info:tooltip", "%1 — line %2", entry.title, entry.line + 1));
        if (entry.level == 1 && m_profile.kind == TextProfile::Kind::Markdown) {
            QFont bold = item->font();
            bold.setBold(true);
            item->setFont(bold);
        }
    }
    if (row >= 0 && row < m_outlineList->count()) {
        m_outlineList->setCurrentRow(row);
    }
}

void TextViewer::setFormatted(bool formatted)
{
    m_formatted = formatted && m_markdown;
    if (m_formatted) {
        // The formatted text is made from what is in the editor now.
        const int scroll = m_markdown->verticalScrollBar()->value();
        m_markdown->setMarkdown(m_document->text());
        styleMarkdown(m_markdown->document(), palette());
        m_markdown->verticalScrollBar()->setValue(scroll);
    } else {
        m_findBar->hide();
    }
    m_stack->setCurrentWidget(m_formatted ? static_cast<QWidget *>(m_markdown) : m_view);
    setFocusProxy(m_stack->currentWidget());
    if (m_wrapButton) {
        // Formatted text always wraps.
        m_wrapButton->setEnabled(!m_formatted);
    }
    if (m_formattedButton && m_formattedButton->isChecked() == m_formatted) {
        const QSignalBlocker blocker(m_formattedButton);
        m_formattedButton->setChecked(!m_formatted);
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
    if (m_formatted) {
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
    m_view->setCursorPosition(KTextEditor::Cursor(entry.line, 0));
    m_view->setScrollPosition(KTextEditor::Cursor(std::max(0, entry.line - 2), 0));
    m_view->setFocus();
}

void TextViewer::openSearch()
{
    if (!m_toolBar) {
        return;
    }
    if (!m_formatted) {
        // The search and replace bar of the editor.
        if (QAction *find = m_view->actionCollection()->action(QStringLiteral("edit_find"))) {
            m_view->setFocus();
            find->trigger();
        }
        return;
    }
    m_findBar->open();
    if (!m_findBar->text().isEmpty()) {
        search(m_findBar->text(), false, true);
    }
}

void TextViewer::search(const QString &text, bool backward, bool fromStart)
{
    if (!m_markdown) {
        return;
    }
    QTextDocument *document = m_markdown->document();
    const QTextCursor current = m_markdown->textCursor();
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
    m_markdown->setTextCursor(found);
    m_markdown->ensureCursorVisible();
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
    if (!m_markdown) {
        return;
    }
    QTextDocument *document = m_markdown->document();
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
    m_markdown->setExtraSelections(selections);
}

QWidget *TextViewer::sidePanel() const
{
    return m_sidePanel;
}

QWidget *TextViewer::toolBar() const
{
    return m_toolBar;
}

bool TextViewer::hasUnsavedChanges() const
{
    return m_document && m_document->isModified();
}

bool TextViewer::save()
{
    if (!m_document || !m_document->isModified()) {
        return true;
    }
    // documentSave() tells the user itself if the file cannot be written.
    return m_document->documentSave();
}

QString TextViewer::unsavedChangesText() const
{
    return xi18nc("@info", "<filename>%1</filename> has changes that are not saved.", m_url.fileName());
}

QList<QAction *> TextViewer::shortcutActions() const
{
    return m_view ? m_view->actionCollection()->actions() : QList<QAction *>();
}

#include "moc_textviewer.cpp"

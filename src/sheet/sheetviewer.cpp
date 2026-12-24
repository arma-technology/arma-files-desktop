/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetviewer.h"

#include "sheetcomments.h"
#include "sheetdocument.h"
#include "sheetlayers.h"
#include "sheetrenderer.h"
#include "sheetthumbnails.h"
#include "sheettools.h"
#include "sheetview.h"

#include <KIO/ApplicationLauncherJob>
#include <KIO/JobUiDelegateFactory>
#include <KLocalizedString>
#include <KMessageBox>
#include <KMessageWidget>
#include <KService>

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QActionGroup>
#include <QLabel>
#include <QMenu>
#include <QInputDialog>
#include <QLineEdit>
#include <QShortcut>
#include <QTabWidget>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace
{
const QString ArmaCadDesktopName = QStringLiteral("arma-cad");

/** ARMA CAD, also without a menu database (found by its desktop file). */
KService::Ptr armaCadService()
{
    KService::Ptr service = KService::serviceByDesktopName(ArmaCadDesktopName);
    if (!service) {
        const QString path = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("applications/%1.desktop").arg(ArmaCadDesktopName));
        if (!path.isEmpty()) {
            service = new KService(path);
        }
    }
    return service && service->isValid() ? service : KService::Ptr();
}

QToolButton *toolButton(const QString &icon, const QString &toolTip, QWidget *parent)
{
    auto button = new QToolButton(parent);
    button->setIcon(QIcon::fromTheme(icon));
    button->setToolTip(toolTip);
    button->setAutoRaise(true);
    return button;
}
}

SheetViewer::SheetViewer(QWidget *parent)
    : ContentViewer(parent)
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_status = new QLabel(this);
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status, 1);
    connect(&m_loading, &QFutureWatcher<Loaded>::finished, this, [this]() {
        // Taken out: the future would keep the document alive.
        Loaded result = m_loading.future().takeResult();
        if (result.document) {
            setUp(std::move(result.document));
        } else {
            showError(result.error);
        }
    });
}

SheetViewer::~SheetViewer()
{
    // Threads still at work share the document; closing does not wait for them.
    if (m_view) {
        m_view->setTool(nullptr);
    }
    m_tool.reset();
    m_finishedTool.reset();
    delete m_search;
    delete m_measure;
    delete m_comments;
    delete m_renderer;
    m_renderer = nullptr;
    delete m_sidePanel;
    delete m_toolBar;
    delete m_view;
}

void SheetViewer::openFile(const QUrl &url, const QString &mimeType)
{
    m_url = url;
    if (!url.isLocalFile()) {
        // Queued, so that the host is connected to loaded() by then.
        QMetaObject::invokeMethod(this, [this]() {
            showError(i18nc("@info", "Only local files can be shown."));
        }, Qt::QueuedConnection);
        return;
    }
    m_status->setText(SheetDocument::isDrawing(mimeType) ? i18nc("@info", "Reading the drawing…") : i18nc("@info", "Reading the document…"));
    const QString fileName = url.toLocalFile();
    m_loading.setFuture(QtConcurrent::run([fileName, mimeType]() {
        Loaded result;
        result.document = SheetDocument::open(fileName, mimeType, &result.error);
        if (result.document && result.document->pageSizes().isEmpty()) {
            result.document.reset();
            result.error = i18nc("@info", "The document has no pages.");
        }
        return result;
    }));
}

bool SheetViewer::isLoaded() const
{
    return m_view;
}

void SheetViewer::showError(const QString &error)
{
    m_status->setText(i18nc("@info", "The file cannot be shown here: %1", error));
    Q_EMIT loaded(false, error);
}

void SheetViewer::setUp(std::shared_ptr<SheetDocument> document)
{
    m_document = std::move(document);
    auto layout = static_cast<QVBoxLayout *>(this->layout());
    m_status->hide();

    const QStringList notes = m_document->notes();
    if (!notes.isEmpty()) {
        m_notes = new KMessageWidget(notes.join(QLatin1Char('\n')), this);
        m_notes->setMessageType(KMessageWidget::Information);
        m_notes->setCloseButtonVisible(true);
        m_notes->setWordWrap(true);
        layout->addWidget(m_notes);
    }

    m_renderer = new SheetRenderer(m_document);
    m_view = new SheetView(m_document.get(), m_renderer, this);
    layout->addWidget(m_view, 1);
    setFocusProxy(m_view);

    m_search = new SheetSearch(m_document, m_view, this);
    layout->addWidget(m_search);
    m_measure = new SheetMeasure(m_document, m_view, this);
    layout->addWidget(m_measure);

    new QShortcut(QKeySequence::Find, this, m_search, &SheetSearch::open, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence::FindNext, this, m_search, &SheetSearch::next, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence::FindPrevious, this, m_search, &SheetSearch::previous, Qt::WidgetWithChildrenShortcut);
    new QShortcut(QKeySequence(Qt::Key_M), m_view, this, [this]() {
        m_measure->setActive(!m_measure->isActive());
    }, Qt::WidgetShortcut);

    connect(m_measure, &SheetMeasure::documentChanged, this, &SheetViewer::documentChanged);

    // Unsaved comments: said once, with a button to save.
    m_unsaved = new KMessageWidget(i18nc("@info", "Comments are not saved in the file yet."), this);
    m_unsaved->setMessageType(KMessageWidget::Warning);
    m_unsaved->setCloseButtonVisible(false);
    auto saveAction = new QAction(QIcon::fromTheme(QStringLiteral("document-save")), i18nc("@action:button", "Save"), m_unsaved);
    connect(saveAction, &QAction::triggered, this, &SheetViewer::save);
    m_unsaved->addAction(saveAction);
    m_unsaved->hide();
    layout->insertWidget(layout->indexOf(m_view), m_unsaved);

    // Side panel: a drawing is one sheet and has layers; a PDF has pages,
    // maybe layers, and comments.
    const bool drawing = m_document->modelUnits();
    SheetLayers *layers = nullptr;
    if (!m_document->layers().isEmpty()) {
        layers = new SheetLayers(m_document.get());
        connect(layers, &SheetLayers::layersChanged, this, [this]() {
            redraw();
            m_measure->contentChanged();
        });
    }
    if (drawing && layers) {
        m_sidePanel = layers;
        m_sidePanel->setObjectName(QStringLiteral("LayersPanel"));
    } else {
        auto thumbnails = new SheetThumbnails(m_document.get(), m_renderer);
        m_thumbnails = thumbnails;
        connect(thumbnails, &SheetThumbnails::pageActivated, m_view, &SheetView::goToPage);
        connect(m_view, &SheetView::currentPageChanged, thumbnails, &SheetThumbnails::setCurrentPage);
        // Icons instead of titles keep the panel as narrow as the pictures.
        auto tabs = new QTabWidget;
        tabs->setDocumentMode(true);
        auto addTab = [tabs](QWidget *page, const QString &icon, const QString &title) {
            const int index = tabs->addTab(page, QIcon::fromTheme(icon), QString());
            tabs->setTabToolTip(index, title);
        };
        addTab(thumbnails, QStringLiteral("view-pages-overview"), i18nc("@title:tab", "Pages"));
        if (layers) {
            addTab(layers, QStringLiteral("layer-visible-on"), i18nc("@title:tab", "Layers"));
        }
        if (m_document->canAnnotate()) {
            m_comments = new SheetComments(m_document.get(), m_view);
            connect(m_comments, &SheetComments::documentChanged, this, &SheetViewer::documentChanged);
            SheetDocument *document = m_document.get();
            auto done = [this](bool changed) {
                finishTool(changed);
            };
            connect(m_comments, &SheetComments::addNoteRequested, this, [this, document, done]() {
                startTool(std::make_unique<SheetClickTool>(m_view, QSizeF(20, 20), [this, document](int page, QPointF point) {
                    bool ok = false;
                    const QString text = QInputDialog::getMultiLineText(m_view, i18nc("@title:window", "Note"), i18nc("@label:textbox", "Text of the note:"), QString(), &ok);
                    if (!ok || text.trimmed().isEmpty()) {
                        return false;
                    }
                    if (!document->addComment(page, point, text.trimmed(), sheetAuthor())) {
                        KMessageBox::error(m_view, i18nc("@info", "The note could not be added."));
                        return false;
                    }
                    return true;
                }, done));
            });
            connect(m_comments, &SheetComments::addPhotoRequested, this, [this, document, done](const QString &file) {
                startTool(std::make_unique<SheetClickTool>(m_view, QSizeF(60, 45), [this, document, file](int page, QPointF point) {
                    bool ok = false;
                    const QString text = QInputDialog::getText(m_view, i18nc("@title:window", "Photo"), i18nc("@label:textbox", "Description (optional):"), QLineEdit::Normal, QString(), &ok);
                    if (!ok) {
                        return false;
                    }
                    if (!document->addPhoto(page, point, file, text.trimmed(), sheetAuthor())) {
                        KMessageBox::error(m_view, i18nc("@info", "The picture could not be added."));
                        return false;
                    }
                    return true;
                }, done));
            });
            connect(m_comments, &SheetComments::moveRequested, this, [this, document, done](int id) {
                startTool(std::make_unique<SheetClickTool>(m_view, QSizeF(20, 20), [this, document, id](int page, QPointF point) {
                    if (!document->moveComment(id, page, point)) {
                        KMessageBox::error(m_view, i18nc("@info", "The comment could not be moved."));
                        return false;
                    }
                    return true;
                }, done));
            });
            connect(m_comments, &SheetComments::addRectangleRequested, this, [this, document]() {
                startTool(std::make_unique<SheetRectangleTool>(document, m_view, [this](bool added) {
                    finishTool(added);
                }));
            });
            addTab(m_comments, QStringLiteral("note"), i18nc("@title:tab", "Comments"));
        }
        m_sidePanel = tabs;
        m_sidePanel->setObjectName(QStringLiteral("PagesPanel"));
    }
    connect(m_view, &SheetView::currentPageChanged, this, &SheetViewer::updatePageLabel);
    connect(m_view, &SheetView::zoomChanged, this, &SheetViewer::updateZoomLabel);
    m_toolBar = createToolBar();
    m_view->setFocus();
    Q_EMIT loaded(true, QString());
}

QWidget *SheetViewer::sidePanel() const
{
    return m_sidePanel;
}

QWidget *SheetViewer::toolBar() const
{
    return m_toolBar;
}

QWidget *SheetViewer::createToolBar()
{
    auto bar = new QWidget;
    auto layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    m_pageLabel = new QLabel(bar);
    m_pageLabel->setContentsMargins(0, 0, 8, 0);
    layout->addWidget(m_pageLabel);

    auto zoomOut = toolButton(QStringLiteral("zoom-out"), i18nc("@info:tooltip", "Zoom out"), bar);
    connect(zoomOut, &QToolButton::clicked, m_view, &SheetView::zoomOut);
    layout->addWidget(zoomOut);

    m_zoomLabel = new QLabel(bar);
    m_zoomLabel->setMinimumWidth(m_zoomLabel->fontMetrics().horizontalAdvance(QStringLiteral("10000 %")));
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_zoomLabel);

    auto zoomIn = toolButton(QStringLiteral("zoom-in"), i18nc("@info:tooltip", "Zoom in"), bar);
    connect(zoomIn, &QToolButton::clicked, m_view, &SheetView::zoomIn);
    layout->addWidget(zoomIn);

    auto fitWidth = toolButton(QStringLiteral("zoom-fit-width"), i18nc("@info:tooltip", "Fit width"), bar);
    connect(fitWidth, &QToolButton::clicked, m_view, &SheetView::fitWidth);
    layout->addWidget(fitWidth);

    auto fitPage = toolButton(QStringLiteral("zoom-fit-best"), i18nc("@info:tooltip", "Whole page"), bar);
    connect(fitPage, &QToolButton::clicked, m_view, &SheetView::fitPage);
    layout->addWidget(fitPage);

    layout->addSpacing(8);
    auto search = toolButton(QStringLiteral("edit-find"), i18nc("@info:tooltip", "Search in the document (Ctrl+F)"), bar);
    connect(search, &QToolButton::clicked, m_search, &SheetSearch::open);
    layout->addWidget(search);

    auto measure = new QToolButton(bar);
    measure->setText(i18nc("@action:button", "Measure"));
    measure->setIcon(QIcon::fromTheme(QStringLiteral("measure")));
    measure->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    measure->setAutoRaise(true);
    measure->setCheckable(true);
    measure->setToolTip(i18nc("@info:tooltip", "Measure distances with snapping to the drawing lines (M)"));
    connect(measure, &QToolButton::toggled, m_measure, &SheetMeasure::setActive);
    connect(m_measure, &SheetMeasure::activeChanged, measure, &QToolButton::setChecked);
    layout->addWidget(measure);

    // Light, dark (as in a CAD program) or black and white drawing.
    const QStringList modes = m_document->backgroundModes();
    if (!modes.isEmpty()) {
        auto background = toolButton(QStringLiteral("color-management"), i18nc("@info:tooltip", "Background of the drawing"), bar);
        background->setPopupMode(QToolButton::InstantPopup);
        auto menu = new QMenu(background);
        auto group = new QActionGroup(menu);
        for (int i = 0; i < modes.size(); ++i) {
            QAction *action = menu->addAction(modes.at(i));
            action->setCheckable(true);
            action->setChecked(i == m_document->backgroundMode());
            group->addAction(action);
            connect(action, &QAction::triggered, this, [this, i]() {
                m_document->setBackgroundMode(i);
                redraw();
            });
        }
        background->setMenu(menu);
        layout->addWidget(background);
    }

    // Editing happens in the full ARMA CAD; this viewer only shows.
    const KService::Ptr armaCad = armaCadService();
    if (armaCad) {
        auto edit = new QToolButton(bar);
        edit->setText(i18nc("@action:button", "Edit"));
        edit->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
        edit->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        edit->setAutoRaise(true);
        edit->setToolTip(i18nc("@info:tooltip", "Editing takes place in ARMA CAD"));
        connect(edit, &QToolButton::clicked, this, &SheetViewer::editInArmaCad);
        layout->addSpacing(8);
        layout->addWidget(edit);
    }

    updatePageLabel();
    updateZoomLabel();
    return bar;
}

bool SheetViewer::hasUnsavedChanges() const
{
    return m_document && m_document->isDirty();
}

bool SheetViewer::save()
{
    if (m_document->changedOnDisk()) {
        return saveCopy();
    }
    QString error;
    if (!m_document->save(&error)) {
        KMessageBox::error(this, i18nc("@info", "The file could not be saved: %1", error));
        return false;
    }
    m_unsaved->animatedHide();
    return true;
}

bool SheetViewer::saveCopy()
{
    // The other version is not overwritten: somebody's work is in it.
    const QFileInfo file(m_url.toLocalFile());
    QString path;
    for (int number = 1; path.isEmpty() || QFileInfo::exists(path); ++number) {
        const QString suffix = number == 1 ? QString() : QLatin1Char(' ') + QString::number(number);
        path = file.dir().filePath(i18nc("@item file name of a copy: original name, number", "%1 (comments%2).pdf", file.completeBaseName(), suffix));
    }
    if (KMessageBox::warningContinueCancel(this,
                                           xi18nc("@info",
                                                  "<filename>%1</filename> was changed by another program after it was opened here, so it is not overwritten.<nl/>"
                                                  "Save your version with the comments as <filename>%2</filename>?",
                                                  file.fileName(),
                                                  QFileInfo(path).fileName()),
                                           i18nc("@title:window", "The File Has Changed"),
                                           KStandardGuiItem::save())
        != KMessageBox::Continue) {
        return false;
    }
    QString error;
    if (!m_document->save(&error, path)) {
        KMessageBox::error(this, i18nc("@info", "The file could not be saved: %1", error));
        return false;
    }
    m_unsaved->animatedHide();
    return true;
}

void SheetViewer::redraw()
{
    m_view->contentChanged();
    if (m_thumbnails) {
        m_thumbnails->contentChanged();
    }
}

void SheetViewer::documentChanged()
{
    redraw();
    if (m_comments) {
        m_comments->refresh();
    }
    if (m_document->isDirty() && !m_unsaved->isVisible()) {
        m_unsaved->animatedShow();
    }
}

void SheetViewer::startTool(std::unique_ptr<SheetTool> tool)
{
    m_measure->setActive(false);
    m_view->setTool(nullptr);
    m_finishedTool.reset();
    m_tool = std::move(tool);
    m_view->setTool(m_tool.get());
    m_view->setFocus();
}

void SheetViewer::finishTool(bool changed)
{
    m_view->setTool(nullptr);
    // Not deleted now: this runs inside a call of the tool.
    m_finishedTool = std::move(m_tool);
    if (changed) {
        documentChanged();
    }
}

void SheetViewer::updatePageLabel()
{
    if (m_pageLabel && m_view) {
        const int page = m_view->currentPage();
        const QString label = m_document->pageLabel(page);
        const QString number = QString::number(page + 1);
        if (m_view->pageCount() == 1) {
            // One sheet: what it is matters more than "page 1 of 1".
            m_pageLabel->setText(m_document->kindLabel());
        } else if (label == number) {
            m_pageLabel->setText(i18nc("@label page %1 of %2", "Page %1 of %2", number, m_view->pageCount()));
        } else {
            m_pageLabel->setText(i18nc("@label page %1 (%2) of %3", "Page %1 (%2) of %3", label, number, m_view->pageCount()));
        }
    }
}

void SheetViewer::updateZoomLabel()
{
    if (m_zoomLabel && m_view) {
        m_zoomLabel->setText(i18nc("@label zoom level", "%1 %", m_view->zoomPercent()));
    }
}

void SheetViewer::editInArmaCad()
{
    const KService::Ptr armaCad = armaCadService();
    if (!armaCad) {
        return;
    }
    auto job = new KIO::ApplicationLauncherJob(armaCad, this);
    job->setUrls({m_url});
    job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, this));
    job->start();
}

#include "moc_sheetviewer.cpp"

/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_VIEWER_H
#define SHEET_VIEWER_H

#include "../contentviewer.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QUrl>
#include <QWidget>

#include <memory>

class KMessageWidget;
class QHBoxLayout;
class QLabel;
class QToolButton;
class SheetDocument;
class SheetComments;
class SheetLayers;
class SheetTool;
class SheetMeasure;
class SheetSearch;
class SheetRenderer;
class SheetThumbnails;
class SheetView;

/**
 * Viewer of PDF documents and CAD drawings (DXF, DWG) ported from ARMA
 * Files. The file is read on a worker thread; until then the viewer says it
 * is loading. The side panel (page pictures, or layers of a drawing) is
 * created separately, so the host can put it next to the view — Dolphin
 * shows it in the left panel of the window.
 */
class SheetViewer : public ContentViewer
{
    Q_OBJECT

public:
    explicit SheetViewer(QWidget *parent = nullptr);
    ~SheetViewer() override;

    /** Starts reading @p url; loaded() tells how it went. */
    void openFile(const QUrl &url, const QString &mimeType) override;

    bool isLoaded() const;

    /** Page pictures or layers for a side panel; owned by the viewer. */
    QWidget *sidePanel() const override;

    /** Page number, zoom and tool buttons; empty until loaded. */
    QWidget *toolBar() const override;

    /** Comments added or deleted and not saved into the file yet. */
    bool hasUnsavedChanges() const override;

    /** Saves the changes into the file; tells the user if it fails. */
    bool save() override;

private:
    struct Loaded {
        std::shared_ptr<SheetDocument> document;
        QString error;
    };

    void setUp(std::shared_ptr<SheetDocument> document);
    void showError(const QString &error);
    QWidget *createToolBar();
    void updatePageLabel();
    void updateZoomLabel();
    void editInArmaCad();
    void documentChanged();
    /** What the document draws changed: pages and page pictures are drawn again. */
    void redraw();
    /** Writes a copy next to a file that another program changed meanwhile. */
    bool saveCopy();
    /** Starts @p tool on the pages; it ends itself through finishTool(). */
    void startTool(std::unique_ptr<SheetTool> tool);
    void finishTool(bool changed);

    QUrl m_url;
    std::shared_ptr<SheetDocument> m_document;
    QFutureWatcher<Loaded> m_loading;
    QLabel *m_status = nullptr;
    KMessageWidget *m_notes = nullptr;
    SheetRenderer *m_renderer = nullptr;
    SheetView *m_view = nullptr;
    QPointer<QWidget> m_sidePanel;
    QPointer<QWidget> m_toolBar;
    SheetSearch *m_search = nullptr;
    SheetMeasure *m_measure = nullptr;
    QPointer<SheetComments> m_comments;
    QPointer<SheetThumbnails> m_thumbnails;
    std::unique_ptr<SheetTool> m_tool;
    /** A finished tool; deleted later, as it finishes inside its own call. */
    std::unique_ptr<SheetTool> m_finishedTool;
    KMessageWidget *m_unsaved = nullptr;
    QPointer<QLabel> m_pageLabel;
    QPointer<QLabel> m_zoomLabel;
};

#endif

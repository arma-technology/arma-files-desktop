/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_VIEW_H
#define SHEET_VIEW_H

#include "sheetlayout.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QImage>
#include <QTimer>

class SheetDocument;
class SheetRenderer;
class SheetView;

/** Something drawn over the pages: search hits, measurements. */
class SheetOverlay
{
public:
    virtual ~SheetOverlay() = default;
    virtual void paintOverlay(QPainter &painter, const SheetView &view) = 0;
};

/**
 * A tool using the mouse on the pages (measuring). Dragging still pans the
 * view; a click without movement goes to the tool.
 */
class SheetTool : public SheetOverlay
{
public:
    virtual void hover(QPointF position, Qt::KeyboardModifiers modifiers) = 0;
    virtual void click(QPointF position, Qt::KeyboardModifiers modifiers) = 0;
    virtual void leave()
    {
    }
    /** @return True if the key was used. */
    virtual bool key(QKeyEvent *event)
    {
        Q_UNUSED(event)
        return false;
    }
};

/**
 * Pages of a SheetDocument one below the other, with zoom up to 1024x that
 * stays sharp: over the image of the whole page the visible part is drawn
 * again at screen resolution (as in ARMA Files).
 */
class SheetView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    SheetView(SheetDocument *document, SheetRenderer *renderer, QWidget *parent = nullptr);

    int pageCount() const;
    int currentPage() const;

    /** Zoom where 100 % means the real size of the page. */
    int zoomPercent() const;

    QSizeF pageSize(int page) const;

    /** Screen position (logical pixels) of point @p point of page @p page. */
    QPointF toScreen(int page, QPointF point) const;

    /** Page under (or nearest to) screen position @p position. */
    int pageAtScreen(QPointF position) const;

    /** Point of page @p page at screen position @p position. */
    QPointF toPage(int page, QPointF position) const;

    /** Logical screen pixels per page unit of page @p page. */
    qreal screenPerUnit(int page) const;

    /** Scrolls so that @p rect of page @p page is in view; zooms out if needed. */
    void showRect(int page, const QRectF &rect);

    /**
     * What the document draws changed (layers): render again. The old
     * pictures stay on screen until the new ones arrive.
     */
    void contentChanged();

    void addOverlay(SheetOverlay *overlay);
    void removeOverlay(SheetOverlay *overlay);
    void setTool(SheetTool *tool);
    SheetTool *tool() const;

public Q_SLOTS:
    void zoomIn();
    void zoomOut();
    void fitWidth();
    void fitPage();
    void goToPage(int page);

Q_SIGNALS:
    void currentPageChanged(int page);
    void zoomChanged();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    bool viewportEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;

private:
    struct RenderedImage {
        QImage image;
        int generation = 0;
        QSize pageSize; ///< Size of the whole page the image belongs to.
        QRect clip; ///< Part of the page, empty for the whole page.
    };

    void slotRendered(const QString &key, quint64 serial, int page, const QRect &clip, const QSize &pageSize, const QImage &image);

    void relayout();
    void setViewport(const SheetViewport &viewport);
    void updateScrollBars();
    void zoomAround(qreal factor, QPointF point);
    void setZoomCentered(qreal zoom, QPointF layoutPoint);

    QRectF pageRect(int page) const;
    QSize pageDeviceSize(int page) const;
    int baseWidthFor(int page) const;
    void requestBase(int page);
    void scheduleDetails();
    void requestDetails();
    void evictImages();

    SheetDocument *m_document;
    SheetRenderer *m_renderer;
    QList<QSizeF> m_pageSizes;
    SheetLayout m_layout;
    SheetViewport m_viewport;
    bool m_laidOut = false;
    qreal m_lastViewHeight = 0;
    bool m_updatingScrollBars = false;
    int m_currentPage = -1;

    QHash<int, RenderedImage> m_pages;
    QHash<int, RenderedImage> m_details;
    QHash<QString, quint64> m_pending;
    QHash<QString, QSize> m_pendingSize;
    QTimer m_detailTimer;
    int m_generation = 0;

    bool m_dragging = false;
    bool m_pressed = false;
    QPointF m_pressPos;
    QPointF m_lastDragPos;
    QPointF m_mousePos;
    bool m_mouseInside = false;

    QList<SheetOverlay *> m_overlays;
    SheetTool *m_tool = nullptr;
};

#endif

/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_VIEW_H
#define SHEET_VIEW_H

#include "sheetlayout.h"

#include <QAbstractScrollArea>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QTimer>

class QToolButton;
class QTouchEvent;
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
 *
 * With a finger (touch screen) the tool gets the same calls: hover() follows
 * an aim that the finger moves like a touchpad pointer, so the finger does not
 * cover the point, and click() comes from the "Place here" button.
 */
class SheetTool : public SheetOverlay
{
public:
    virtual void hover(QPointF position, Qt::KeyboardModifiers modifiers) = 0;
    virtual void click(QPointF position, Qt::KeyboardModifiers modifiers) = 0;
    virtual void leave()
    {
    }
    /** The tool is now used with a finger (true) or with the mouse (false): hints change. */
    virtual void touchChanged(bool touch)
    {
        Q_UNUSED(touch)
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
    ~SheetView() override;

    /** Pixels of the page images this view keeps in memory. */
    qint64 cachedPixels() const;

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

    /** True while the tool is used with a finger: it follows aim(), not the mouse. */
    bool touchAim() const;
    QPointF aim() const;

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
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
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

    // Touch screen (as in ARMA Files): one finger pans and flings, two fingers
    // zoom and pan, a double tap zooms in or back out. With a tool the finger
    // moves the aim instead of the drawing.
    void touchEvent(QTouchEvent *event);
    void tap(QPointF position);
    void doubleTapZoom(QPointF position);
    void startFling();
    void flingStep();
    void stopFling();
    void setTouchAim(bool on);
    void setAim(QPointF position);
    void moveAim(QPointF delta);
    void placeAtAim();
    void layoutPlaceButton();
    void hoverTool();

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
    bool isPageInView(int page) const;
    /** Drops queued renders of pages that scrolled away before their turn. */
    void cancelUnseen();
    /** Hidden (another tab is shown): keeps only the picture of the current page. */
    void releaseImages();
    /** Keeps the images of all views together within the limit. */
    static void evictImages();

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
    QHash<QString, QRect> m_pendingClip;
    QTimer m_detailTimer;
    QTimer m_releaseTimer;
    int m_generation = 0;

    bool m_dragging = false;
    bool m_pressed = false;
    QPointF m_pressPos;
    QPointF m_lastDragPos;
    QPointF m_mousePos;
    bool m_mouseInside = false;

    QList<SheetOverlay *> m_overlays;
    SheetTool *m_tool = nullptr;

    QElapsedTimer m_clock;
    int m_touchId = -1; ///< Finger that pans; -1 after a pinch until a finger is alone again.
    QPointF m_touchStart;
    QPointF m_touchLast;
    qint64 m_touchBeginTime = 0;
    bool m_touchMoved = false;
    bool m_touchPinched = false;
    qreal m_pinchDistance = 0;
    QPointF m_pinchCentroid;
    QList<QPair<qint64, QPointF>> m_touchSamples; ///< Recent positions for the fling speed.
    qint64 m_lastTapTime = -1;
    QPointF m_lastTapPos;
    QTimer m_flingTimer;
    QPointF m_flingVelocity; ///< Logical pixels per second.
    qint64 m_flingLast = 0;
    bool m_touchAim = false;
    QPointF m_aim;
    QToolButton *m_placeButton = nullptr;
    bool m_touchOnButton = false;
};

#endif

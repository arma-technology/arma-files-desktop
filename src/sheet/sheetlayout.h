/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_LAYOUT_H
#define SHEET_LAYOUT_H

#include <QList>
#include <QPointF>
#include <QRect>
#include <QSizeF>

/**
 * Placement of the document pages at zoom 1, in logical screen pixels.
 * All pages share the width of the view minus the margin; heights follow
 * their proportions, so an A0 sheet and an A4 page in one file both fit.
 *
 * Ported from ARMA Files (viewer/sheet/SheetLayout.kt).
 */
class SheetLayout
{
public:
    SheetLayout() = default;
    SheetLayout(const QList<QSizeF> &pageSizes, qreal viewWidth, qreal margin, qreal gap);

    qreal viewWidth() const { return m_viewWidth; }
    qreal margin() const { return m_margin; }
    qreal pageWidth() const { return m_pageWidth; }
    qreal height() const { return m_height; }
    int pageCount() const { return m_heights.size(); }
    qreal pageTop(int page) const { return m_tops.at(page); }
    qreal pageHeight(int page) const { return m_heights.at(page); }

    /** Page and fractions of its width and height at layout point (@p x, @p y). */
    void anchorAt(qreal x, qreal y, int *page, qreal *fractionX, qreal *fractionY) const;

    /** Inverse of anchorAt(): layout point at zoom 1. */
    QPointF pointOf(int page, qreal fractionX, qreal fractionY) const;

    /** Smallest zoom: the tallest page fits completely into @p viewHeight. */
    qreal minZoom(qreal viewHeight) const;

    /** Largest zoom: offsets above a few million pixels lose precision. */
    qreal maxZoom() const;

    /** Page containing layout point @p y. */
    int pageAt(qreal y) const;

private:
    qreal m_viewWidth = 1;
    qreal m_margin = 0;
    qreal m_gap = 0;
    qreal m_pageWidth = 1;
    qreal m_height = 0;
    QList<qreal> m_heights;
    QList<qreal> m_tops;
};

/**
 * Zoom and offset of the view. Layout point p (at zoom 1) is shown on screen
 * at p * zoom - (x, y). Kept in one value so zoom and offset always change
 * together.
 */
struct SheetViewport {
    qreal zoom = 1;
    qreal x = 0;
    qreal y = 0;

    SheetViewport panned(qreal dx, qreal dy) const;

    /** Zoom change keeping screen point (@p fx, @p fy) in place. */
    SheetViewport zoomedAround(qreal factor, qreal fx, qreal fy, qreal minZoom, qreal maxZoom) const;

    /**
     * Viewport kept inside the document. A document smaller than the view is
     * centred instead of sticking to the top left corner.
     */
    SheetViewport clamped(const SheetLayout &layout, qreal viewHeight, qreal maxZoom) const;

    /** Viewport with layout point (@p px, @p py) in the middle of the view. */
    static SheetViewport centeredOn(qreal px, qreal py, qreal zoom, qreal viewWidth, qreal viewHeight);

    /** The same document point stays in the middle after the layout changed. */
    SheetViewport relaidOut(const SheetLayout &oldLayout, qreal oldHeight, const SheetLayout &newLayout, qreal newHeight) const;
};

/** Ported from ARMA Files (viewer/sheet/RenderBudget.kt). */
namespace RenderBudget
{
/** Pixels of one rendered image; ~48 MB in ARGB32. */
constexpr qint64 MaxPixels = 12'000'000;

/** Image size within the budget keeping the page proportions. */
QSize fit(int requestedWidth, qreal pageWidth, qreal pageHeight);

/**
 * Visible part of a page shown at @p pageSize device pixels, to be rendered
 * separately at screen resolution. Empty if the page is off screen or the
 * whole-page image of width @p baseWidth is sharp enough.
 */
QRect detailRegion(QPointF pageTopLeft, QSize pageSize, QSize viewSize, int baseWidth);
}

#endif

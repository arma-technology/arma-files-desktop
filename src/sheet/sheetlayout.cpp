/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetlayout.h"

#include <QRect>

#include <algorithm>
#include <cmath>

namespace
{
/** Lower bound of zooming out, so a very tall page does not shrink to a line. */
constexpr qreal MinFitZoom = 0.05;
/** Largest view offset in pixels that still keeps half a pixel of precision. */
constexpr qreal MaxOffset = 8'000'000;
/** Zoom available even in the longest document. */
constexpr qreal LongDocumentZoom = 64;
constexpr qreal MaxZoom = 1024;
}

SheetLayout::SheetLayout(const QList<QSizeF> &pageSizes, qreal viewWidth, qreal margin, qreal gap)
    : m_viewWidth(viewWidth)
    , m_margin(margin)
    , m_gap(gap)
    , m_pageWidth(std::max<qreal>(viewWidth - 2 * margin, 1))
{
    m_heights.reserve(pageSizes.size());
    m_tops.reserve(pageSizes.size());
    qreal y = margin;
    for (const QSizeF &size : pageSizes) {
        const qreal height = m_pageWidth * std::max(size.height(), 1e-6) / std::max(size.width(), 1e-6);
        m_tops.append(y);
        m_heights.append(height);
        y += height + gap;
    }
    m_height = m_tops.isEmpty() ? 0 : m_tops.last() + m_heights.last() + margin;
}

void SheetLayout::anchorAt(qreal x, qreal y, int *page, qreal *fractionX, qreal *fractionY) const
{
    *page = pageAt(y);
    *fractionX = (x - m_margin) / m_pageWidth;
    *fractionY = m_heights.isEmpty() ? 0 : (y - m_tops.at(*page)) / m_heights.at(*page);
}

QPointF SheetLayout::pointOf(int page, qreal fractionX, qreal fractionY) const
{
    if (m_heights.isEmpty()) {
        return {};
    }
    return {m_margin + fractionX * m_pageWidth, m_tops.at(page) + fractionY * m_heights.at(page)};
}

qreal SheetLayout::minZoom(qreal viewHeight) const
{
    if (m_heights.isEmpty()) {
        return 1;
    }
    const qreal tallest = *std::max_element(m_heights.cbegin(), m_heights.cend());
    return std::clamp(viewHeight / (tallest + 2 * m_margin), MinFitZoom, 1.0);
}

qreal SheetLayout::maxZoom() const
{
    return std::clamp(MaxOffset / std::max({m_height, m_viewWidth, 1.0}), LongDocumentZoom, MaxZoom);
}

int SheetLayout::pageAt(qreal y) const
{
    if (m_tops.isEmpty()) {
        return 0;
    }
    int low = 0;
    int high = m_tops.size() - 1;
    while (low < high) {
        const int mid = (low + high + 1) / 2;
        if (m_tops.at(mid) <= y) {
            low = mid;
        } else {
            high = mid - 1;
        }
    }
    return low;
}

SheetViewport SheetViewport::panned(qreal dx, qreal dy) const
{
    return {zoom, x - dx, y - dy};
}

SheetViewport SheetViewport::zoomedAround(qreal factor, qreal fx, qreal fy, qreal minZoom, qreal maxZoom) const
{
    const qreal next = std::clamp(zoom * factor, minZoom, maxZoom);
    const qreal applied = next / zoom;
    return {next, (x + fx) * applied - fx, (y + fy) * applied - fy};
}

SheetViewport SheetViewport::clamped(const SheetLayout &layout, qreal viewHeight, qreal maxZoom) const
{
    const qreal z = std::clamp(zoom, layout.minZoom(viewHeight), maxZoom);
    const qreal contentWidth = layout.viewWidth() * z;
    const qreal clampedX = contentWidth <= layout.viewWidth() ? -(layout.viewWidth() - contentWidth) / 2 : std::clamp(x, 0.0, contentWidth - layout.viewWidth());
    const qreal contentHeight = layout.height() * z;
    const qreal clampedY = contentHeight <= viewHeight ? -(viewHeight - contentHeight) / 2 : std::clamp(y, 0.0, contentHeight - viewHeight);
    return {z, clampedX, clampedY};
}

SheetViewport SheetViewport::centeredOn(qreal px, qreal py, qreal zoom, qreal viewWidth, qreal viewHeight)
{
    return {zoom, px * zoom - viewWidth / 2, py * zoom - viewHeight / 2};
}

SheetViewport SheetViewport::relaidOut(const SheetLayout &oldLayout, qreal oldHeight, const SheetLayout &newLayout, qreal newHeight) const
{
    int page;
    qreal fractionX;
    qreal fractionY;
    oldLayout.anchorAt((x + oldLayout.viewWidth() / 2) / zoom, (y + oldHeight / 2) / zoom, &page, &fractionX, &fractionY);
    const QPointF point = newLayout.pointOf(page, fractionX, fractionY);
    return centeredOn(point.x(), point.y(), zoom, newLayout.viewWidth(), newHeight);
}

QSize RenderBudget::fit(int requestedWidth, qreal pageWidth, qreal pageHeight)
{
    const qreal safeWidth = std::max(pageWidth, 1e-6);
    const qreal safeHeight = std::max(pageHeight, 1e-6);
    const int width = std::max(requestedWidth, 1);
    const int height = std::max(1, int(width * safeHeight / safeWidth));
    const qint64 pixels = qint64(width) * height;
    if (pixels <= MaxPixels) {
        return {width, height};
    }
    const qreal factor = std::sqrt(qreal(MaxPixels) / pixels);
    return {std::max(1, int(width * factor)), std::max(1, int(height * factor))};
}

QRect RenderBudget::detailRegion(QPointF pageTopLeft, QSize pageSize, QSize viewSize, int baseWidth)
{
    // A few percent of stretching is invisible, and each region is another render.
    constexpr qreal DetailThreshold = 1.1;
    constexpr int MinDetailSide = 8;
    if (pageSize.isEmpty() || pageSize.width() <= baseWidth * DetailThreshold) {
        return {};
    }
    const int left = int(std::clamp(-pageTopLeft.x(), 0.0, qreal(pageSize.width())));
    const int top = int(std::clamp(-pageTopLeft.y(), 0.0, qreal(pageSize.height())));
    const int right = int(std::clamp(std::ceil(viewSize.width() - pageTopLeft.x()), 0.0, qreal(pageSize.width())));
    const int bottom = int(std::clamp(std::ceil(viewSize.height() - pageTopLeft.y()), 0.0, qreal(pageSize.height())));
    if (right - left < MinDetailSide || bottom - top < MinDetailSide) {
        return {};
    }
    return QRect(QPoint(left, top), QPoint(right - 1, bottom - 1));
}

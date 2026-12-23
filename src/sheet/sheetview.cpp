/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetview.h"

#include "sheetdocument.h"
#include "../memorytrim.h"
#include "sheetrenderer.h"

#include <KLocalizedString>

#include <QApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QLineF>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPointingDevice>
#include <QScrollBar>
#include <QSet>
#include <QStyleHints>
#include <QToolButton>
#include <QTouchEvent>
#include <QWheelEvent>

#include <unistd.h>

#include <algorithm>
#include <cmath>

namespace
{
constexpr qreal Margin = 12;
constexpr qreal Gap = 12;
constexpr qreal ZoomStep = 1.25;
/**
 * Pixels of page images kept in memory by all views together: ~320 MB in
 * ARGB32, but at most an eighth of the RAM (a tablet with 2 GB and a 32-bit
 * process would run out of memory, not only of the cache).
 */
qint64 cachePixels()
{
    static const qint64 pixels = []() {
        const long pages = sysconf(_SC_PHYS_PAGES);
        const long pageSize = sysconf(_SC_PAGESIZE);
        qint64 limit = 80'000'000;
        if (pages > 0 && pageSize > 0) {
            limit = std::min<qint64>(limit, qint64(pages) * pageSize / 8 / 4);
        }
        if (sizeof(void *) == 4) {
            // 3 GB of addresses hold the program, the libraries and the document too.
            limit = std::min<qint64>(limit, 60'000'000);
        }
        return std::max<qint64>(limit, 20'000'000);
    }();
    return pixels;
}
/** A view hidden this long gives its images back; going through tabs does not. */
constexpr int ReleaseDelay = 3000;

/** All views of the program (main thread only); they share the limit. */
QList<SheetView *> &allViews()
{
    static QList<SheetView *> views;
    return views;
}

qint64 pixelsOf(const QImage &image)
{
    return qint64(image.width()) * image.height();
}

/** A finger moves this far (logical pixels) before a touch is a pan, not a tap. */
constexpr qreal TouchSlop = 12;
/** Two taps closer than this (logical pixels) are a double tap. */
constexpr qreal DoubleTapSlop = 40;
/** A touch held longer than this is not a tap. */
constexpr qint64 TapTimeout = 500;
/** Slowing down of a fling: speed falls by e every 1/FlingFriction s (as Android's scroller, roughly). */
constexpr qreal FlingFriction = 3.0;
/** A fling stops below this speed (logical pixels per second). */
constexpr qreal FlingMinSpeed = 40;
/** The aim pushed into this band at the edge of the view scrolls the drawing. */
constexpr qreal AimEdge = 24;
/** The detail image covers a bit more than the view, so small pans stay sharp. */
constexpr qreal DetailOverscan = 0.25;

QString baseKey(int page)
{
    return QStringLiteral("p%1").arg(page);
}

QString detailKey(int page)
{
    return QStringLiteral("d%1").arg(page);
}
}

SheetView::SheetView(SheetDocument *document, SheetRenderer *renderer, QWidget *parent)
    : QAbstractScrollArea(parent)
    , m_document(document)
    , m_renderer(renderer)
    , m_pageSizes(document->pageSizes())
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setAttribute(Qt::WA_AcceptTouchEvents);
    viewport()->setCursor(Qt::OpenHandCursor);

    m_detailTimer.setSingleShot(true);
    m_detailTimer.setInterval(80);
    connect(&m_detailTimer, &QTimer::timeout, this, &SheetView::requestDetails);
    connect(m_renderer, &SheetRenderer::rendered, this, &SheetView::slotRendered);

    m_releaseTimer.setSingleShot(true);
    m_releaseTimer.setInterval(ReleaseDelay);
    connect(&m_releaseTimer, &QTimer::timeout, this, &SheetView::releaseImages);
    allViews().append(this);

    m_clock.start();
    m_flingTimer.setInterval(16);
    connect(&m_flingTimer, &QTimer::timeout, this, &SheetView::flingStep);

    // With a finger the tool point is placed by this button: a tap would put
    // it under the finger, where it cannot be seen.
    m_placeButton = new QToolButton(viewport());
    m_placeButton->setText(i18nc("@action:button place a measurement point at the aim", "Place here"));
    m_placeButton->setIcon(QIcon::fromTheme(QStringLiteral("list-add")));
    m_placeButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_placeButton->setFocusPolicy(Qt::NoFocus);
    m_placeButton->setAutoRaise(false);
    m_placeButton->setIconSize(QSize(24, 24));
    m_placeButton->setMinimumHeight(48);
    m_placeButton->setStyleSheet(QStringLiteral("QToolButton { padding: 6px 18px; font-weight: bold; }"));
    m_placeButton->hide();
    connect(m_placeButton, &QToolButton::clicked, this, &SheetView::placeAtAim);
}

SheetView::~SheetView()
{
    allViews().removeAll(this);
}

int SheetView::pageCount() const
{
    return m_pageSizes.size();
}

int SheetView::currentPage() const
{
    return std::max(m_currentPage, 0);
}

int SheetView::zoomPercent() const
{
    if (m_pageSizes.isEmpty()) {
        return 100;
    }
    if (m_document->modelUnits()) {
        // A drawing has no paper size: 100 % is the whole sheet in view.
        return qRound(m_viewport.zoom / std::min(m_layout.minZoom(viewport()->height()), 1.0) * 100);
    }
    // A PDF point is 1/72 inch.
    const qreal shownPerPoint = m_layout.pageWidth() * m_viewport.zoom / std::max(m_pageSizes.at(currentPage()).width(), 1e-6);
    const qreal realPerPoint = logicalDpiX() / 72.0;
    return qRound(shownPerPoint / realPerPoint * 100);
}

QSizeF SheetView::pageSize(int page) const
{
    return m_pageSizes.value(page);
}

qreal SheetView::screenPerUnit(int page) const
{
    return m_layout.pageWidth() * m_viewport.zoom / std::max(m_pageSizes.value(page).width(), 1e-6);
}

QPointF SheetView::toScreen(int page, QPointF point) const
{
    const QRectF rect = pageRect(page);
    return rect.topLeft() + point * screenPerUnit(page);
}

int SheetView::pageAtScreen(QPointF position) const
{
    return m_layout.pageAt((position.y() + m_viewport.y) / m_viewport.zoom);
}

QPointF SheetView::toPage(int page, QPointF position) const
{
    const QRectF rect = pageRect(page);
    return (position - rect.topLeft()) / screenPerUnit(page);
}

void SheetView::showRect(int page, const QRectF &rect)
{
    const qreal unit = m_layout.pageWidth() / std::max(m_pageSizes.value(page).width(), 1e-6);
    // Layout coordinates of the rectangle at zoom 1.
    const QRectF target(QPointF(Margin, m_layout.pageTop(page)) + rect.topLeft() * unit, rect.size() * unit);
    qreal zoom = m_viewport.zoom;
    // A hit larger than the view would not show whole; zoom out to fit it.
    const qreal fit = std::min(viewport()->width() * 0.8 / std::max(target.width(), 1e-6), viewport()->height() * 0.8 / std::max(target.height(), 1e-6));
    // A hit too small to read (a text in a whole drawing) is zoomed into.
    const qreal readable = 40 / std::max(target.height(), 1e-6);
    zoom = std::clamp(std::max(zoom, std::min(readable, fit)), 0.0, std::min(fit, m_layout.maxZoom()));
    const QRectF onScreen(target.topLeft() * zoom - QPointF(m_viewport.x, m_viewport.y), target.size() * zoom);
    if (qFuzzyCompare(zoom, m_viewport.zoom) && QRectF(viewport()->rect()).adjusted(20, 20, -20, -20).contains(onScreen)) {
        viewport()->update();
        return;
    }
    setViewport(SheetViewport::centeredOn(target.center().x(), target.center().y(), zoom, viewport()->width(), viewport()->height()));
}

void SheetView::contentChanged()
{
    ++m_generation;
    m_pending.clear();
    m_pendingSize.clear();
    m_pendingClip.clear();
    m_renderer->cancel(QStringLiteral("p"));
    m_renderer->cancel(QStringLiteral("d"));
    m_details.clear();
    scheduleDetails();
    viewport()->update();
}

void SheetView::addOverlay(SheetOverlay *overlay)
{
    if (!m_overlays.contains(overlay)) {
        m_overlays.append(overlay);
    }
    viewport()->update();
}

void SheetView::removeOverlay(SheetOverlay *overlay)
{
    m_overlays.removeAll(overlay);
    viewport()->update();
}

void SheetView::setTool(SheetTool *tool)
{
    if (m_tool != tool) {
        m_touchAim = false;
        m_placeButton->hide();
    }
    m_tool = tool;
    viewport()->setMouseTracking(tool);
    viewport()->setCursor(tool ? Qt::CrossCursor : Qt::OpenHandCursor);
    if (tool && m_mouseInside) {
        tool->hover(m_mousePos, QGuiApplication::keyboardModifiers());
    }
    viewport()->update();
}

SheetTool *SheetView::tool() const
{
    return m_tool;
}

bool SheetView::touchAim() const
{
    return m_touchAim;
}

QPointF SheetView::aim() const
{
    return m_aim;
}

void SheetView::zoomIn()
{
    zoomAround(ZoomStep, QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0));
}

void SheetView::zoomOut()
{
    zoomAround(1 / ZoomStep, QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0));
}

void SheetView::fitWidth()
{
    const int page = currentPage();
    // Keep the part of the page that is in the middle of the view.
    const qreal centerY = (m_viewport.y + viewport()->height() / 2.0) / m_viewport.zoom;
    const qreal y = std::clamp(centerY, m_layout.pageTop(page), m_layout.pageTop(page) + m_layout.pageHeight(page));
    setZoomCentered(1, QPointF(m_layout.viewWidth() / 2, y));
}

void SheetView::fitPage()
{
    const int page = currentPage();
    const qreal zoom = std::min(m_layout.minZoom(viewport()->height()), 1.0);
    setZoomCentered(zoom, QPointF(m_layout.viewWidth() / 2, m_layout.pageTop(page) + m_layout.pageHeight(page) / 2));
}

void SheetView::goToPage(int page)
{
    if (page < 0 || page >= pageCount()) {
        return;
    }
    SheetViewport next = m_viewport;
    const qreal pageScreenHeight = m_layout.pageHeight(page) * m_viewport.zoom;
    if (pageScreenHeight <= viewport()->height()) {
        // Whole page fits: put it in the middle.
        next.y = (m_layout.pageTop(page) + m_layout.pageHeight(page) / 2) * m_viewport.zoom - viewport()->height() / 2.0;
    } else {
        next.y = (m_layout.pageTop(page) - Margin) * m_viewport.zoom;
    }
    setViewport(next);
}

void SheetView::relayout()
{
    const QSize size = viewport()->size();
    if (size.isEmpty() || m_pageSizes.isEmpty()) {
        return;
    }
    const SheetLayout oldLayout = m_layout;
    m_layout = SheetLayout(m_pageSizes, size.width(), Margin, Gap);

    if (!m_laidOut) {
        m_laidOut = true;
        m_viewport = SheetViewport{}.clamped(m_layout, size.height(), m_layout.maxZoom());
        if (pageCount() == 1) {
            // A single sheet (a drawing) is easiest to read whole.
            fitPage();
        } else {
            setViewport(m_viewport);
        }
    } else {
        setViewport(m_viewport.relaidOut(oldLayout, m_lastViewHeight, m_layout, size.height()));
    }
    // The real size in percent depends on the width of the view too.
    Q_EMIT zoomChanged();
}

void SheetView::setViewport(const SheetViewport &viewport)
{
    const SheetViewport clamped = viewport.clamped(m_layout, this->viewport()->height(), m_layout.maxZoom());
    const bool zoomChangedNow = !qFuzzyCompare(clamped.zoom, m_viewport.zoom);
    m_viewport = clamped;
    m_lastViewHeight = this->viewport()->height();
    updateScrollBars();

    const int page = m_layout.pageAt((m_viewport.y + this->viewport()->height() / 2.0) / m_viewport.zoom);
    if (page != m_currentPage) {
        m_currentPage = page;
        Q_EMIT currentPageChanged(page);
    }
    if (zoomChangedNow) {
        Q_EMIT zoomChanged();
    }
    scheduleDetails();
    // The page moved under the mouse or the aim: snap again.
    hoverTool();
    this->viewport()->update();
}

void SheetView::hoverTool()
{
    if (!m_tool) {
        return;
    }
    if (m_touchAim) {
        m_tool->hover(m_aim, QGuiApplication::keyboardModifiers());
    } else if (m_mouseInside) {
        m_tool->hover(m_mousePos, QGuiApplication::keyboardModifiers());
    }
}

void SheetView::updateScrollBars()
{
    m_updatingScrollBars = true;
    const qreal contentWidth = m_layout.viewWidth() * m_viewport.zoom;
    const qreal contentHeight = m_layout.height() * m_viewport.zoom;
    const int viewWidth = viewport()->width();
    const int viewHeight = viewport()->height();

    horizontalScrollBar()->setRange(0, std::max(0, int(std::ceil(contentWidth - viewWidth))));
    horizontalScrollBar()->setPageStep(viewWidth);
    horizontalScrollBar()->setSingleStep(40);
    horizontalScrollBar()->setValue(int(std::max<qreal>(m_viewport.x, 0)));

    verticalScrollBar()->setRange(0, std::max(0, int(std::ceil(contentHeight - viewHeight))));
    verticalScrollBar()->setPageStep(viewHeight);
    verticalScrollBar()->setSingleStep(40);
    verticalScrollBar()->setValue(int(std::max<qreal>(m_viewport.y, 0)));
    m_updatingScrollBars = false;
}

void SheetView::scrollContentsBy(int dx, int dy)
{
    Q_UNUSED(dx)
    Q_UNUSED(dy)
    if (m_updatingScrollBars) {
        return;
    }
    SheetViewport next = m_viewport;
    if (horizontalScrollBar()->maximum() > 0) {
        next.x = horizontalScrollBar()->value();
    }
    if (verticalScrollBar()->maximum() > 0) {
        next.y = verticalScrollBar()->value();
    }
    setViewport(next);
}

void SheetView::zoomAround(qreal factor, QPointF point)
{
    setViewport(m_viewport.zoomedAround(factor, point.x(), point.y(), m_layout.minZoom(viewport()->height()), m_layout.maxZoom()));
}

void SheetView::setZoomCentered(qreal zoom, QPointF layoutPoint)
{
    setViewport(SheetViewport::centeredOn(layoutPoint.x(), layoutPoint.y(), zoom, viewport()->width(), viewport()->height()));
}

QRectF SheetView::pageRect(int page) const
{
    const qreal zoom = m_viewport.zoom;
    return QRectF(Margin * zoom - m_viewport.x,
                  m_layout.pageTop(page) * zoom - m_viewport.y,
                  m_layout.pageWidth() * zoom,
                  m_layout.pageHeight(page) * zoom);
}

QSize SheetView::pageDeviceSize(int page) const
{
    const QRectF rect = pageRect(page);
    const qreal dpr = devicePixelRatioF();
    return QSize(std::max(1, qRound(rect.width() * dpr)), std::max(1, qRound(rect.height() * dpr)));
}

int SheetView::baseWidthFor(int page) const
{
    // Rendering at the shown size, rounded up to a few steps, so that zooming
    // does not render the page again at every wheel notch.
    const int shown = pageDeviceSize(page).width();
    const int base = std::max(1024, qRound(viewport()->width() * devicePixelRatioF()));
    static constexpr int small[] = {128, 256, 512};
    for (int step : small) {
        if (shown <= step) {
            return step;
        }
    }
    if (shown <= base) {
        return base;
    }
    return shown <= base * 2 ? base * 2 : base * 3;
}

void SheetView::requestBase(int page)
{
    const QSize wanted = RenderBudget::fit(baseWidthFor(page), m_pageSizes.at(page).width(), m_pageSizes.at(page).height());
    const QString key = baseKey(page);
    const auto existing = m_pages.constFind(page);
    if (existing != m_pages.constEnd() && existing->image.width() == wanted.width() && existing->generation == m_generation) {
        return;
    }
    if (m_pending.contains(key) && m_pendingSize.value(key) == wanted) {
        return;
    }
    const quint64 serial = m_renderer->request({key, 0, SheetRenderer::Page, page, wanted, QRect()});
    m_pending.insert(key, serial);
    m_pendingSize.insert(key, wanted);
}

void SheetView::scheduleDetails()
{
    m_detailTimer.start();
}

void SheetView::requestDetails()
{
    const QSize viewSize = viewport()->size() * devicePixelRatioF();
    const qreal dpr = devicePixelRatioF();
    QSet<int> wanted;
    for (int page = 0; page < pageCount(); ++page) {
        const QRectF rect = pageRect(page);
        if (!rect.intersects(QRectF(viewport()->rect()))) {
            continue;
        }
        const QSize pageSize = pageDeviceSize(page);
        const int baseWidth = m_pages.value(page).image.width();
        if (baseWidth == 0) {
            continue; // the whole page comes first
        }
        const QRect visible = RenderBudget::detailRegion(rect.topLeft() * dpr, pageSize, viewSize, baseWidth);
        if (visible.isEmpty()) {
            continue;
        }
        wanted.insert(page);

        const auto existing = m_details.constFind(page);
        if (existing != m_details.constEnd() && existing->pageSize == pageSize && existing->clip.contains(visible)) {
            continue;
        }
        const QString key = detailKey(page);
        const int dx = int(visible.width() * DetailOverscan);
        const int dy = int(visible.height() * DetailOverscan);
        QRect clip = visible.adjusted(-dx, -dy, dx, dy).intersected(QRect(QPoint(0, 0), pageSize));
        if (qint64(clip.width()) * clip.height() > RenderBudget::MaxPixels) {
            clip = visible;
        }
        // The one on its way is enough only if it still covers the view.
        if (m_pending.contains(key) && m_pendingSize.value(key) == pageSize && m_pendingClip.value(key).contains(visible)) {
            continue;
        }
        const quint64 serial = m_renderer->request({key, 0, SheetRenderer::Detail, page, pageSize, clip});
        m_pending.insert(key, serial);
        m_pendingSize.insert(key, pageSize);
        m_pendingClip.insert(key, clip);
    }

    // Details of pages that scrolled away are not needed any more.
    for (auto it = m_details.begin(); it != m_details.end();) {
        if (!wanted.contains(it.key())) {
            it = m_details.erase(it);
        } else {
            ++it;
        }
    }
    cancelUnseen();
}

bool SheetView::isPageInView(int page) const
{
    return pageRect(page).intersects(QRectF(viewport()->rect()));
}

void SheetView::cancelUnseen()
{
    const QStringList keys = m_pending.keys();
    for (const QString &key : keys) {
        const int page = QStringView(key).mid(1).toInt();
        // One being drawn now is no longer in the queue; its picture is kept.
        if (!isPageInView(page) && m_renderer->cancelJob(key)) {
            m_pending.remove(key);
            m_pendingSize.remove(key);
            m_pendingClip.remove(key);
        }
    }
}

void SheetView::slotRendered(const QString &key, quint64 serial, int page, const QRect &clip, const QSize &pageSize, const QImage &image)
{
    if (m_pending.value(key) != serial) {
        return; // a newer request replaced this one
    }
    m_pending.remove(key);
    m_pendingSize.remove(key);
    m_pendingClip.remove(key);
    if (image.isNull()) {
        return;
    }
    if (clip.isEmpty()) {
        m_pages.insert(page, {image, m_generation, pageSize, QRect()});
        scheduleDetails();
    } else {
        m_details.insert(page, {image, m_generation, pageSize, clip});
    }
    evictImages();
    if (!isVisible()) {
        // Finished after the tab was left.
        m_releaseTimer.start();
    }
    viewport()->update();
}

qint64 SheetView::cachedPixels() const
{
    qint64 total = 0;
    for (const RenderedImage &rendered : m_pages) {
        total += pixelsOf(rendered.image);
    }
    for (const RenderedImage &rendered : m_details) {
        total += pixelsOf(rendered.image);
    }
    return total;
}

void SheetView::releaseImages()
{
    if (isVisible()) {
        return;
    }
    m_renderer->cancel(QStringLiteral("p"));
    m_renderer->cancel(QStringLiteral("d"));
    m_pending.clear();
    m_pendingSize.clear();
    m_pendingClip.clear();
    m_details.clear();
    // The page in view stays, so that coming back shows it at once.
    const int current = currentPage();
    m_pages.removeIf([current](const std::pair<const int &, RenderedImage &> &entry) {
        return entry.first != current;
    });
    trimMemory();
}

void SheetView::evictImages()
{
    qint64 total = 0;
    for (const SheetView *view : std::as_const(allViews())) {
        total += view->cachedPixels();
    }
    if (total <= cachePixels()) {
        return;
    }
    // Hidden views first, then the pages farthest from the one in view.
    struct Candidate {
        SheetView *view;
        int page;
        bool visible;
        int distance;
    };
    QList<Candidate> candidates;
    for (SheetView *view : std::as_const(allViews())) {
        const bool visible = view->isVisible();
        const int current = view->currentPage();
        for (auto it = view->m_pages.cbegin(); it != view->m_pages.cend(); ++it) {
            // A page in view would be drawn again at once.
            if (!visible || !view->isPageInView(it.key())) {
                candidates.append({view, it.key(), visible, std::abs(it.key() - current)});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        return a.visible != b.visible ? !a.visible : a.distance > b.distance;
    });
    for (const Candidate &candidate : std::as_const(candidates)) {
        if (total <= cachePixels()) {
            break;
        }
        total -= pixelsOf(candidate.view->m_pages.take(candidate.page).image);
    }
}

void SheetView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), palette().color(QPalette::Window).darker(118));
    if (!m_laidOut) {
        return;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    const QRectF view(viewport()->rect());
    const qreal dpr = devicePixelRatioF();
    const int first = m_layout.pageAt(m_viewport.y / m_viewport.zoom);
    for (int page = first; page < pageCount(); ++page) {
        const QRectF rect = pageRect(page);
        if (rect.top() > view.bottom()) {
            break;
        }
        if (!rect.intersects(view)) {
            continue;
        }
        painter.fillRect(rect.adjusted(1, 2, 1, 2), QColor(0, 0, 0, 50));
        painter.fillRect(rect, QColor::fromRgb(m_document->paperColor()));

        const auto base = m_pages.constFind(page);
        if (base != m_pages.constEnd()) {
            painter.drawImage(rect, base->image);
        }
        const auto detail = m_details.constFind(page);
        if (detail != m_details.constEnd() && detail->pageSize == pageDeviceSize(page)) {
            const QRectF target(rect.topLeft() + QPointF(detail->clip.topLeft()) / dpr, QSizeF(detail->clip.size()) / dpr);
            painter.drawImage(target, detail->image);
        }
        requestBase(page);
    }
    cancelUnseen();

    painter.setRenderHint(QPainter::Antialiasing);
    for (SheetOverlay *overlay : std::as_const(m_overlays)) {
        painter.save();
        overlay->paintOverlay(painter, *this);
        painter.restore();
    }
    if (m_tool) {
        m_tool->paintOverlay(painter, *this);
    }
}

void SheetView::showEvent(QShowEvent *event)
{
    QAbstractScrollArea::showEvent(event);
    m_releaseTimer.stop();
    scheduleDetails();
}

void SheetView::hideEvent(QHideEvent *event)
{
    QAbstractScrollArea::hideEvent(event);
    // Not when the window is only minimized: then isVisible() stays true.
    if (!isVisible()) {
        m_releaseTimer.start();
    }
}

void SheetView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    relayout();
    layoutPlaceButton();
    if (m_touchAim) {
        setAim(m_aim);
    }
}

bool SheetView::viewportEvent(QEvent *event)
{
    switch (event->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel: {
        auto touch = static_cast<QTouchEvent *>(event);
        // Only a touch screen; a touchpad keeps moving the mouse pointer.
        if (touch->device() && touch->device()->type() == QInputDevice::DeviceType::TouchScreen) {
            touchEvent(touch);
            return true;
        }
        break;
    }
    default:
        break;
    }
    if (event->type() == QEvent::NativeGesture) {
        auto gesture = static_cast<QNativeGestureEvent *>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            zoomAround(1 + gesture->value(), gesture->position());
            return true;
        }
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void SheetView::wheelEvent(QWheelEvent *event)
{
    stopFling();
    if (event->modifiers() & Qt::ControlModifier) {
        const qreal factor = std::pow(1.0015, event->angleDelta().y());
        zoomAround(factor, event->position());
        event->accept();
        return;
    }
    QPointF delta = event->pixelDelta();
    if (delta.isNull()) {
        delta = QPointF(event->angleDelta()) / 120.0 * QApplication::wheelScrollLines() * 20;
    }
    if (event->modifiers() & Qt::ShiftModifier) {
        delta = QPointF(delta.y(), delta.x());
    }
    setViewport(m_viewport.panned(delta.x(), delta.y()));
    event->accept();
}

void SheetView::mousePressEvent(QMouseEvent *event)
{
    stopFling();
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        m_pressed = true;
        // Middle button always pans; the left one only once the mouse moves
        // with a tool, so that a click can place a point.
        m_dragging = !m_tool || event->button() == Qt::MiddleButton;
        m_pressPos = event->position();
        m_lastDragPos = event->position();
        if (m_dragging) {
            viewport()->setCursor(Qt::ClosedHandCursor);
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void SheetView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_touchAim && event->pointingDevice() && event->pointingDevice()->type() == QInputDevice::DeviceType::Mouse) {
        // Back to the mouse: the tool follows the pointer again.
        setTouchAim(false);
    }
    m_mousePos = event->position();
    m_mouseInside = true;
    if (m_pressed && !m_dragging && (event->position() - m_pressPos).manhattanLength() > QApplication::startDragDistance()) {
        m_dragging = true;
        viewport()->setCursor(Qt::ClosedHandCursor);
    }
    if (m_dragging) {
        const QPointF delta = event->position() - m_lastDragPos;
        m_lastDragPos = event->position();
        setViewport(m_viewport.panned(delta.x(), delta.y()));
        event->accept();
        return;
    }
    if (m_tool) {
        m_tool->hover(event->position(), event->modifiers());
        viewport()->update();
        return;
    }
    QAbstractScrollArea::mouseMoveEvent(event);
}

void SheetView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_pressed) {
        const bool clicked = !m_dragging && event->button() == Qt::LeftButton;
        m_pressed = false;
        m_dragging = false;
        viewport()->setCursor(m_tool ? Qt::CrossCursor : Qt::OpenHandCursor);
        if (clicked && m_tool) {
            m_tool->click(event->position(), event->modifiers());
            viewport()->update();
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void SheetView::keyReleaseEvent(QKeyEvent *event)
{
    if ((event->key() == Qt::Key_Shift || event->key() == Qt::Key_Alt) && m_tool && m_mouseInside) {
        m_tool->hover(m_mousePos, event->modifiers());
        viewport()->update();
    }
    QAbstractScrollArea::keyReleaseEvent(event);
}

void SheetView::leaveEvent(QEvent *event)
{
    m_mouseInside = false;
    if (m_tool && !m_touchAim) {
        m_tool->leave();
        viewport()->update();
    }
    QAbstractScrollArea::leaveEvent(event);
}

void SheetView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_tool) {
        // Two quick clicks are two points of a measurement.
        m_tool->click(event->position(), event->modifiers());
        viewport()->update();
        return;
    }
    doubleTapZoom(event->position());
}

void SheetView::doubleTapZoom(QPointF position)
{
    // As double tap in ARMA Files: zoom into the point, or back out.
    const qreal fitZoom = pageCount() == 1 ? std::min(m_layout.minZoom(viewport()->height()), 1.0) : 1.0;
    if (m_viewport.zoom < fitZoom * 1.8) {
        zoomAround(fitZoom * 3 / m_viewport.zoom, position);
    } else if (pageCount() == 1) {
        fitPage();
    } else {
        zoomAround(1 / m_viewport.zoom, position);
    }
}

void SheetView::keyPressEvent(QKeyEvent *event)
{
    if (m_tool && m_tool->key(event)) {
        viewport()->update();
        return;
    }
    if ((event->key() == Qt::Key_Shift || event->key() == Qt::Key_Alt) && m_tool && m_mouseInside) {
        // Modifiers change snapping: show it at once, not on the next move.
        m_tool->hover(m_mousePos, event->modifiers());
        viewport()->update();
    }
    switch (event->key()) {
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoomIn();
        return;
    case Qt::Key_Minus:
        zoomOut();
        return;
    case Qt::Key_Home:
        goToPage(0);
        return;
    case Qt::Key_End:
        goToPage(pageCount() - 1);
        return;
    case Qt::Key_PageDown:
    case Qt::Key_Space:
        if (verticalScrollBar()->maximum() == 0 || verticalScrollBar()->value() == verticalScrollBar()->maximum()) {
            goToPage(currentPage() + 1);
        } else {
            setViewport(m_viewport.panned(0, -viewport()->height() * 0.9));
        }
        return;
    case Qt::Key_PageUp:
        setViewport(m_viewport.panned(0, viewport()->height() * 0.9));
        return;
    default:
        break;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void SheetView::touchEvent(QTouchEvent *event)
{
    event->accept();
    const qint64 now = m_clock.elapsed();
    if (event->type() == QEvent::TouchCancel) {
        m_touchOnButton = false;
        m_placeButton->setDown(false);
        m_touchId = -1;
        m_pinchDistance = 0;
        m_touchSamples.clear();
        return;
    }

    QList<QEventPoint> down;
    for (const QEventPoint &point : event->points()) {
        if (point.state() != QEventPoint::Released) {
            down.append(point);
        }
    }

    // The "Place here" button lies on the viewport, which takes the touches
    // for it (Qt gives them to the nearest widget accepting touch).
    if (event->type() == QEvent::TouchBegin && m_placeButton->isVisible()
        && m_placeButton->geometry().contains(event->points().constFirst().position().toPoint())) {
        m_touchOnButton = true;
        m_placeButton->setDown(true);
        return;
    }
    if (m_touchOnButton) {
        const bool over = m_placeButton->geometry().contains(event->points().constFirst().position().toPoint());
        m_placeButton->setDown(over);
        if (event->type() == QEvent::TouchEnd) {
            m_touchOnButton = false;
            m_placeButton->setDown(false);
            if (over) {
                m_placeButton->click();
            }
        }
        return;
    }

    if (event->type() == QEvent::TouchBegin) {
        stopFling();
        const QPointF position = event->points().constFirst().position();
        m_touchStart = position;
        m_touchLast = position;
        m_touchId = event->points().constFirst().id();
        m_touchBeginTime = now;
        m_touchMoved = false;
        m_touchPinched = false;
        m_pinchDistance = 0;
        m_touchSamples = {{now, position}};
        if (m_tool && !m_touchAim) {
            // The aim starts in the middle, where it is not under the finger.
            setTouchAim(true);
        }
    }

    if (down.size() >= 2) {
        // Two fingers zoom and pan together. With a tool the zoom keeps the
        // point under the aim, which would otherwise run away at each gesture.
        const QPointF a = down.at(0).position();
        const QPointF b = down.at(1).position();
        const qreal distance = std::max(QLineF(a, b).length(), 1.0);
        const QPointF centroid = (a + b) / 2;
        if (m_pinchDistance > 0) {
            const qreal factor = distance / m_pinchDistance;
            const QPointF pan = centroid - m_pinchCentroid;
            const QPointF focus = m_touchAim ? m_aim : centroid;
            const SheetViewport zoomed =
                m_viewport.zoomedAround(factor, focus.x(), focus.y(), m_layout.minZoom(viewport()->height()), m_layout.maxZoom());
            setViewport(zoomed.panned(pan.x(), pan.y()));
        }
        m_pinchDistance = distance;
        m_pinchCentroid = centroid;
        m_touchMoved = true;
        m_touchPinched = true;
        m_touchId = -1;
        m_touchSamples.clear();
    } else if (down.size() == 1) {
        // One finger pans in both directions at once, also the one left
        // after a pinch. With a tool it moves the aim, the drawing moves only
        // with two fingers (or when the aim is pushed to the edge).
        m_pinchDistance = 0;
        const QEventPoint &point = down.constFirst();
        if (point.id() != m_touchId) {
            m_touchId = point.id();
            m_touchLast = point.position();
            m_touchSamples.clear();
        }
        const QPointF delta = point.position() - m_touchLast;
        m_touchLast = point.position();
        if (!m_touchMoved && QLineF(point.position(), m_touchStart).length() > TouchSlop) {
            m_touchMoved = true;
        }
        if (m_touchMoved && !delta.isNull()) {
            if (m_tool) {
                moveAim(delta);
            } else {
                setViewport(m_viewport.panned(delta.x(), delta.y()));
            }
        }
        m_touchSamples.append({now, point.position()});
        while (m_touchSamples.size() > 2 && now - m_touchSamples.constFirst().first > 100) {
            m_touchSamples.removeFirst();
        }
    }

    if (event->type() == QEvent::TouchEnd) {
        if (m_touchMoved && !m_touchPinched && !m_tool) {
            startFling();
        } else if (!m_touchMoved && now - m_touchBeginTime < TapTimeout) {
            tap(m_touchStart);
        }
        m_touchId = -1;
        m_pinchDistance = 0;
    }
}

void SheetView::tap(QPointF position)
{
    const qint64 now = m_clock.elapsed();
    if (m_lastTapTime >= 0 && now - m_lastTapTime < QGuiApplication::styleHints()->mouseDoubleClickInterval()
        && QLineF(position, m_lastTapPos).length() < DoubleTapSlop) {
        m_lastTapTime = -1;
        doubleTapZoom(position);
        return;
    }
    m_lastTapTime = now;
    m_lastTapPos = position;
    if (m_tool) {
        // A tap moves the aim there; it is set exactly by dragging, when the
        // finger does not cover it.
        setAim(position);
    }
}

void SheetView::startFling()
{
    if (m_touchSamples.size() < 2) {
        return;
    }
    const auto &first = m_touchSamples.constFirst();
    const auto &last = m_touchSamples.constLast();
    // A finger that stopped before lifting does not fling.
    if (m_clock.elapsed() - last.first > 60) {
        return;
    }
    const qreal seconds = std::max<qint64>(last.first - first.first, 1) / 1000.0;
    m_flingVelocity = (last.second - first.second) / seconds;
    if (QLineF(QPointF(), m_flingVelocity).length() < FlingMinSpeed * 4) {
        return;
    }
    m_flingLast = m_clock.elapsed();
    m_flingTimer.start();
}

void SheetView::flingStep()
{
    const qint64 now = m_clock.elapsed();
    const qreal seconds = std::max<qint64>(now - m_flingLast, 1) / 1000.0;
    m_flingLast = now;
    const SheetViewport before = m_viewport;
    setViewport(m_viewport.panned(m_flingVelocity.x() * seconds, m_flingVelocity.y() * seconds));
    // At the edge of the document that direction stops.
    if (qFuzzyCompare(before.x, m_viewport.x)) {
        m_flingVelocity.setX(0);
    }
    if (qFuzzyCompare(before.y, m_viewport.y)) {
        m_flingVelocity.setY(0);
    }
    m_flingVelocity *= std::exp(-FlingFriction * seconds);
    if (QLineF(QPointF(), m_flingVelocity).length() < FlingMinSpeed) {
        stopFling();
    }
}

void SheetView::stopFling()
{
    m_flingTimer.stop();
    m_flingVelocity = QPointF();
}

void SheetView::setTouchAim(bool on)
{
    if (m_touchAim == on) {
        return;
    }
    m_touchAim = on;
    if (on) {
        m_aim = QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0);
        layoutPlaceButton();
        m_placeButton->show();
        m_placeButton->raise();
    } else {
        m_placeButton->hide();
    }
    if (m_tool) {
        m_tool->touchChanged(on);
        if (on) {
            m_tool->hover(m_aim, QGuiApplication::keyboardModifiers());
        } else if (!m_mouseInside) {
            m_tool->leave();
        }
    }
    viewport()->update();
}

void SheetView::setAim(QPointF position)
{
    const QRectF area = QRectF(viewport()->rect());
    m_aim = QPointF(std::clamp(position.x(), area.left(), area.right()), std::clamp(position.y(), area.top(), area.bottom()));
    hoverTool();
    viewport()->update();
}

void SheetView::moveAim(QPointF delta)
{
    // Like a pointer on a touchpad. Pushed into the band at the edge the aim
    // scrolls the drawing; once the drawing goes no further, the aim reaches
    // the very edge, so the edges and corners of the sheet can be measured too.
    const qreal width = viewport()->width();
    const qreal height = viewport()->height();
    const QPointF desired = m_aim + delta;
    const QPointF inside(std::clamp(desired.x(), AimEdge, std::max(width - AimEdge, AimEdge)),
                         std::clamp(desired.y(), AimEdge, std::max(height - AimEdge, AimEdge)));
    const QPointF overflow = desired - inside;
    QPointF scrolled;
    if (!overflow.isNull()) {
        const SheetViewport before = m_viewport;
        // Not through setViewport's hover: the aim is set right after.
        const bool aimWas = m_touchAim;
        m_touchAim = false;
        setViewport(m_viewport.panned(-overflow.x(), -overflow.y()));
        m_touchAim = aimWas;
        scrolled = QPointF(m_viewport.x - before.x, m_viewport.y - before.y);
    }
    setAim(desired - scrolled);
}

void SheetView::placeAtAim()
{
    if (!m_tool) {
        return;
    }
    m_tool->click(m_aim, QGuiApplication::keyboardModifiers());
    // The tool may have changed what it shows at the aim (the second point).
    hoverTool();
    viewport()->update();
}

void SheetView::layoutPlaceButton()
{
    if (!m_placeButton) {
        return;
    }
    m_placeButton->adjustSize();
    const QSize size = m_placeButton->sizeHint().expandedTo(QSize(0, 48));
    m_placeButton->setGeometry((viewport()->width() - size.width()) / 2, viewport()->height() - size.height() - 16, size.width(), size.height());
}

#include "moc_sheetview.cpp"

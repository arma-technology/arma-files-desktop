/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "touchscroll.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QLineF>
#include <QMouseEvent>
#include <QPointer>
#include <QPointingDevice>
#include <QScrollBar>
#include <QScrollEvent>
#include <QScrollPrepareEvent>
#include <QScroller>
#include <QScrollerProperties>
#include <QTimer>
#include <QTouchEvent>

namespace
{
/** A finger moves this far (logical pixels) before a touch is a scroll. */
constexpr qreal Slop = 12;
/** A finger held this long without moving opens the context menu. */
constexpr int LongPress = 600;

/**
 * Takes the touches of a viewport, so that Qt does not turn them into mouse
 * presses and drags as well (a drag would select text while QScroller
 * scrolls it). A short tap becomes a click, a long press the context menu.
 */
class TouchTaps : public QObject
{
public:
    explicit TouchTaps(QWidget *viewport)
        : QObject(viewport)
        , m_viewport(viewport)
    {
        m_longPress.setSingleShot(true);
        m_longPress.setInterval(LongPress);
        connect(&m_longPress, &QTimer::timeout, this, &TouchTaps::longPress);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != m_viewport) {
            return false;
        }
        switch (event->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
            break;
        default:
            return false;
        }
        auto touch = static_cast<QTouchEvent *>(event);
        if (!touch->device() || touch->device()->type() != QInputDevice::DeviceType::TouchScreen) {
            return false;
        }
        touch->accept();
        const QEventPoint &point = touch->points().constFirst();
        switch (event->type()) {
        case QEvent::TouchBegin:
            m_start = point.position();
            m_globalStart = point.globalPosition();
            m_tracking = true;
            m_longPress.start();
            break;
        case QEvent::TouchUpdate:
            if (touch->points().size() > 1 || QLineF(point.position(), m_start).length() > Slop) {
                cancel();
            }
            break;
        case QEvent::TouchEnd:
            if (m_tracking && m_longPress.isActive()) {
                cancel();
                click();
            }
            cancel();
            break;
        default:
            cancel();
            break;
        }
        return true;
    }

private:
    void cancel()
    {
        m_tracking = false;
        m_longPress.stop();
    }

    void click()
    {
        // As a mouse click, so items are chosen and links opened as before.
        for (QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent mouse(type,
                              m_start,
                              m_start,
                              m_globalStart,
                              Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                              Qt::NoModifier,
                              QPointingDevice::primaryPointingDevice());
            if (!m_viewport) {
                return;
            }
            QApplication::sendEvent(m_viewport, &mouse);
        }
    }

    void longPress()
    {
        if (!m_tracking || !m_viewport) {
            return;
        }
        m_tracking = false;
        // The item under the finger first, as a right click would choose it.
        QMouseEvent press(QEvent::MouseButtonPress,
                          m_start,
                          m_start,
                          m_globalStart,
                          Qt::RightButton,
                          Qt::RightButton,
                          Qt::NoModifier,
                          QPointingDevice::primaryPointingDevice());
        QApplication::sendEvent(m_viewport, &press);
        QContextMenuEvent menu(QContextMenuEvent::Mouse, m_start.toPoint(), m_globalStart.toPoint());
        QApplication::sendEvent(m_viewport, &menu);
    }

    QPointer<QWidget> m_viewport;
    QTimer m_longPress;
    QPointF m_start;
    QPointF m_globalStart;
    bool m_tracking = false;
};

/**
 * QScroller speaks in pixels of content; a widget that is no scroll area gets
 * them translated to the values of its scroll bars.
 */
class ScrollBarTarget : public QObject
{
public:
    ScrollBarTarget(QWidget *viewport, QScrollBar *vertical, QScrollBar *horizontal)
        : QObject(viewport)
        , m_viewport(viewport)
        , m_vertical(vertical)
        , m_horizontal(horizontal)
    {
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != m_viewport) {
            return false;
        }
        if (event->type() == QEvent::ScrollPrepare) {
            auto prepare = static_cast<QScrollPrepareEvent *>(event);
            prepare->setViewportSize(m_viewport->size());
            prepare->setContentPosRange(QRectF(0, 0, range(m_horizontal) * horizontalUnit(), range(m_vertical) * verticalUnit()));
            prepare->setContentPos(QPointF(value(m_horizontal) * horizontalUnit(), value(m_vertical) * verticalUnit()));
            prepare->accept();
            return true;
        }
        if (event->type() == QEvent::Scroll) {
            const QPointF position = static_cast<QScrollEvent *>(event)->contentPos();
            if (m_vertical) {
                m_vertical->setValue(m_vertical->minimum() + qRound(position.y() / verticalUnit()));
            }
            if (m_horizontal) {
                m_horizontal->setValue(m_horizontal->minimum() + qRound(position.x() / horizontalUnit()));
            }
            return true;
        }
        return false;
    }

private:
    static int range(const QScrollBar *bar)
    {
        return bar ? bar->maximum() - bar->minimum() : 0;
    }

    static int value(const QScrollBar *bar)
    {
        return bar ? bar->value() - bar->minimum() : 0;
    }

    /** Pixels of one step of the vertical bar: a row, if it counts rows. */
    qreal verticalUnit() const
    {
        if (!m_vertical || m_vertical->pageStep() <= 0) {
            return 1;
        }
        return std::max<qreal>(1, qreal(m_viewport->height()) / m_vertical->pageStep());
    }

    qreal horizontalUnit() const
    {
        return 1;
    }

    QPointer<QWidget> m_viewport;
    QPointer<QScrollBar> m_vertical;
    QPointer<QScrollBar> m_horizontal;
};

void enableScroller(QWidget *viewport)
{
    viewport->setAttribute(Qt::WA_AcceptTouchEvents);
    viewport->installEventFilter(new TouchTaps(viewport));
    QScroller::grabGesture(viewport, QScroller::TouchGesture);
    QScroller *scroller = QScroller::scroller(viewport);
    QScrollerProperties properties = scroller->scrollerProperties();
    // A desktop list does not bounce at its ends.
    properties.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QVariant::fromValue(QScrollerProperties::OvershootAlwaysOff));
    properties.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QVariant::fromValue(QScrollerProperties::OvershootAlwaysOff));
    scroller->setScrollerProperties(properties);
}
}

void TouchScroll::enable(QAbstractScrollArea *area)
{
    if (auto view = qobject_cast<QAbstractItemView *>(area)) {
        view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    }
    enableScroller(area->viewport());
}

void TouchScroll::enable(QWidget *viewport, QScrollBar *vertical, QScrollBar *horizontal)
{
    // QScroller asks the widget itself (ScrollPrepare) and moves it (Scroll).
    viewport->installEventFilter(new ScrollBarTarget(viewport, vertical, horizontal));
    enableScroller(viewport);
}
